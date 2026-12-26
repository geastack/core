// `{...object}` in JSX, for a native build.
//
// A native build gives a component its props, and an element its attributes,
// by name: there is no object in which a name could be looked up while the app
// runs, and the compiler refuses a spread attribute for that reason. An object
// in a native app has the keys its type has, so the spread is written out in
// the staged source, before the Vite build and the compiler read it:
// `<Row {...task} />` becomes `<Row label={task.label} note={task.note} />`.
//
// What is written:
//   - an object literal gives the keys it has, each with the value it has;
//   - any other object gives the keys of its type, each read from the object;
//   - a key that the component or the element does not take is left out, as is
//     `key`, and `children` when something stands between the tags;
//   - the order of the attributes means what it means in the browser: what is
//     written after a spread wins over it, and a spread wins over what stands
//     before it.
//
// What stops the build, because the answer is not known when the app is built:
//   - an object whose type does not say which keys it has (`any`, `unknown`, an
//     index signature, a union of types with different keys);
//   - an optional key, or an object that may be missing, after something that
//     already gave the same name;
//   - an object that would have to be worked out once for each key (a call, a
//     literal inside a condition).
import fs from 'node:fs'
import path from 'node:path'

const ATTRIBUTE_NAME = /^[A-Za-z_$][\w$-]*$/
const IDENTIFIER = /^[A-Za-z_$][\w$]*$/

export class SpreadPropsError extends Error {}

// `(x)`, `x as T`, `x!` and `x satisfies T` are `x`.
function bare(ts, node) {
  while (
    ts.isParenthesizedExpression(node) ||
    ts.isAsExpression(node) ||
    ts.isNonNullExpression(node) ||
    ts.isSatisfiesExpression(node)
  ) {
    node = node.expression
  }
  return node
}

// True for an expression that reads and does nothing else, so that it can be
// written once for each key.
function isPlainRead(ts, node) {
  node = bare(ts, node)
  if (ts.isIdentifier(node) || node.kind === ts.SyntaxKind.ThisKeyword) return true
  if (ts.isPropertyAccessExpression(node)) return isPlainRead(ts, node.expression)
  if (ts.isElementAccessExpression(node)) {
    const key = bare(ts, node.argumentExpression)
    return isPlainRead(ts, node.expression) && (ts.isStringLiteralLike(key) || ts.isNumericLiteral(key) || ts.isIdentifier(key))
  }
  if (ts.isConditionalExpression(node)) {
    return isPlainRead(ts, node.condition) && isPlainRead(ts, node.whenTrue) && isPlainRead(ts, node.whenFalse)
  }
  if (ts.isBinaryExpression(node)) {
    const operator = node.operatorToken.kind
    const logical =
      operator === ts.SyntaxKind.AmpersandAmpersandToken ||
      operator === ts.SyntaxKind.BarBarToken ||
      operator === ts.SyntaxKind.QuestionQuestionToken
    return logical && isPlainRead(ts, node.left) && isPlainRead(ts, node.right)
  }
  return false
}

// True for an object that the source itself says may be missing.
function readsAsMissing(ts, node) {
  node = bare(ts, node)
  if (ts.isConditionalExpression(node) || ts.isBinaryExpression(node)) return true
  if (ts.isPropertyAccessExpression(node) || ts.isElementAccessExpression(node)) {
    return !!node.questionDotToken || readsAsMissing(ts, node.expression)
  }
  return false
}

function hasSpreadAttribute(ts, source) {
  let found = false
  const visit = (node) => {
    if (found) return
    if (ts.isJsxSpreadAttribute(node)) found = true
    else ts.forEachChild(node, visit)
  }
  visit(source)
  return found
}

function scriptKindOf(ts, file) {
  return file.endsWith('.jsx') ? ts.ScriptKind.JSX : ts.ScriptKind.TSX
}

/**
 * Writes out every spread attribute in the given staged sources.
 *
 * `files` are the staged source files, `configPath` the staged app's
 * `tsconfig.json`. `overlay` gives the text of files that are not on the disk
 * (or not yet), and `compilerOptions` stands in for the project file. `nameOf`
 * says how a file is named in an error. Returns the new text of each file that
 * has a spread attribute; nothing is written to the disk.
 */
export function writeOutSpreadProps({ ts, files, configPath, compilerOptions, overlay = new Map(), nameOf = (file) => file }) {
  const textOf = (file) => overlay.get(file) ?? fs.readFileSync(file, 'utf8')
  const candidates = []
  for (const file of files) {
    if (!/\.[jt]sx$/.test(file)) continue
    const text = textOf(file)
    if (!/\{\s*\.\.\./.test(text)) continue
    const source = ts.createSourceFile(file, text, ts.ScriptTarget.Latest, false, scriptKindOf(ts, file))
    if (hasSpreadAttribute(ts, source)) candidates.push(file)
  }
  const written = new Map()
  if (candidates.length === 0) return written

  const roots = new Set(candidates)
  let options = compilerOptions
  if (!options) {
    options = {}
    if (configPath && fs.existsSync(configPath)) {
      const parsed = ts.getParsedCommandLineOfConfigFile(configPath, {}, {
        ...ts.sys,
        onUnRecoverableConfigFileDiagnostic: () => {},
      })
      if (parsed) {
        options = parsed.options
        // The declarations of the app say what its tags and modules are.
        for (const name of parsed.fileNames) if (name.endsWith('.d.ts')) roots.add(name)
      }
    }
  }
  options = {
    ...options,
    noEmit: true,
    jsx: options.jsx ?? ts.JsxEmit.Preserve,
    allowJs: options.allowJs || candidates.some((file) => file.endsWith('.jsx')),
  }
  const host = ts.createCompilerHost(options, true)
  const readFile = host.readFile.bind(host)
  const fileExists = host.fileExists.bind(host)
  const getSourceFile = host.getSourceFile.bind(host)
  host.readFile = (file) => overlay.get(path.resolve(file)) ?? readFile(file)
  host.fileExists = (file) => overlay.has(path.resolve(file)) || fileExists(file)
  if (overlay.size > 0 && host.directoryExists) {
    const directoryExists = host.directoryExists.bind(host)
    const directories = new Set()
    for (const file of overlay.keys()) {
      for (let dir = path.dirname(file); !directories.has(dir); dir = path.dirname(dir)) directories.add(dir)
    }
    host.directoryExists = (dir) => directories.has(path.resolve(dir)) || directoryExists(dir)
  }
  host.getSourceFile = (file, languageVersion, ...rest) => {
    const text = overlay.get(path.resolve(file))
    return text === undefined
      ? getSourceFile(file, languageVersion, ...rest)
      : ts.createSourceFile(file, text, languageVersion, true)
  }
  const program = ts.createProgram({ rootNames: [...roots], options, host })
  const checker = program.getTypeChecker()
  const nothing = ts.TypeFlags.Undefined | ts.TypeFlags.Null | ts.TypeFlags.Void

  // The members of a type that stand for an object.
  const membersOf = (type) => (type.isUnion() ? type.types : [type]).filter((member) => !(member.flags & nothing))

  // The names a tag takes: `null` when it takes whatever it is given.
  const takenBy = (target) => {
    const tagName = target.tagName
    const types = []
    let known = false
    if (ts.isIdentifier(tagName) && /^[a-z]/.test(tagName.text)) {
      const type = checker.getContextualType(target.attributes)
      if (type) {
        known = true
        types.push(type)
      }
    } else {
      const tag = checker.getTypeAtLocation(tagName)
      const typeOf = (symbol) => checker.getTypeOfSymbolAtLocation(symbol, tagName)
      const first = (signature) => {
        known = true
        const param = signature.parameters[0]
        if (param) types.push(typeOf(param))
      }
      const construct = tag.getConstructSignatures()
      if (construct.length > 0) {
        const instance = construct[0].getReturnType()
        const template = instance.getProperty('template')
        const signature = template && typeOf(template).getCallSignatures()[0]
        if (signature) first(signature)
        const props = instance.getProperty('props')
        if (props) {
          known = true
          types.push(typeOf(props))
        }
      } else if (tag.getCallSignatures().length > 0) first(tag.getCallSignatures()[0])
    }
    if (!known) return null
    const members = []
    for (const type of types) {
      if (type.flags & (ts.TypeFlags.Any | ts.TypeFlags.Unknown)) return null
      for (const member of membersOf(type)) {
        if (checker.getIndexInfosOfType(member).some((info) => info.keyType.flags & ts.TypeFlags.String)) return null
        members.push(member)
      }
    }
    return (name) => members.some((member) => !!checker.getPropertyOfType(member, name))
  }

  // What a spread copies from an object of a class: its fields, not what its
  // class has for every object.
  const isCopied = (symbol) => {
    const name = String(symbol.escapedName)
    if (name.startsWith('__@') || name.startsWith('__#')) return false
    if (symbol.flags & ts.SymbolFlags.Prototype) return false
    const declarations = symbol.declarations ?? []
    const ofClass = declarations.some((declaration) => declaration.parent && ts.isClassLike(declaration.parent))
    if (ofClass && symbol.flags & (ts.SymbolFlags.Method | ts.SymbolFlags.GetAccessor | ts.SymbolFlags.SetAccessor)) {
      return false
    }
    const hidden = ts.ModifierFlags.Private | ts.ModifierFlags.Protected | ts.ModifierFlags.Static
    return !declarations.some((declaration) => ts.getCombinedModifierFlags(declaration) & hidden)
  }

  for (const file of candidates) {
    const source = program.getSourceFile(file)
    const text = source.text
    const fail = (node, message, hint) => {
      const { line, character } = source.getLineAndCharacterOfPosition(node.getStart(source))
      return new SpreadPropsError(`${nameOf(file)}:${line + 1}:${character + 1}: ${message}\n  ${hint}`)
    }
    const targets = []
    const collect = (node) => {
      if (
        (ts.isJsxOpeningElement(node) || ts.isJsxSelfClosingElement(node)) &&
        node.attributes.properties.some((attr) => ts.isJsxSpreadAttribute(attr))
      ) {
        targets.push(node)
      }
      ts.forEachChild(node, collect)
    }
    collect(source)
    const spanOf = (target) => {
      const attrs = target.attributes.properties
      return [attrs[0].getStart(source), attrs[attrs.length - 1].end]
    }
    // The text of a node with the spreads inside it written out.
    const rewritten = (start, end, inside) => {
      let out = ''
      let at = start
      for (const target of targets) {
        if (!inside(target)) continue
        const [from, to] = spanOf(target)
        if (from < at) continue
        out += text.slice(at, from) + attributesOf(target)
        at = to
      }
      return out + text.slice(at, end)
    }
    const print = (node) => {
      const start = node.getStart(source)
      return rewritten(start, node.end, (target) => target.getStart(source) >= start && target.end <= node.end)
    }

    // The keys of an object that is not a literal: name -> whether the object may be without it.
    const keysOf = (object, label, node) => {
      const type = checker.getTypeAtLocation(object)
      const unknown = (why) =>
        fail(
          node,
          `the keys of ${label} are not known when the app is built: ${why}.`,
          'A native build gives a tag its attributes by name. Give the object a type that names its keys, or write the attributes out.',
        )
      if (type.flags & (ts.TypeFlags.Any | ts.TypeFlags.Unknown)) {
        throw unknown(`its type is ${checker.typeToString(type)}`)
      }
      const all = type.isUnion() ? type.types : [type]
      const members = membersOf(type)
      const missing = members.length < all.length || readsAsMissing(ts, object)
      const keys = new Map()
      let names
      for (const member of members) {
        if (!(member.flags & (ts.TypeFlags.Object | ts.TypeFlags.Intersection))) {
          throw unknown(`${checker.typeToString(member)} is not an object with named keys`)
        }
        if (checker.getIndexInfosOfType(member).length > 0) {
          throw unknown(`${checker.typeToString(member)} can have any key`)
        }
        const own = new Set()
        for (const symbol of checker.getPropertiesOfType(member)) {
          if (!isCopied(symbol)) continue
          own.add(symbol.name)
          keys.set(symbol.name, keys.get(symbol.name) || !!(symbol.flags & ts.SymbolFlags.Optional))
        }
        if (names && (names.size !== own.size || [...own].some((name) => !names.has(name)))) {
          throw unknown(`it is one of ${members.length} types that have different keys (${checker.typeToString(type)})`)
        }
        names = own
      }
      return { keys, missing }
    }

    const done = new Map()
    function attributesOf(target) {
      const known = done.get(target)
      if (known !== undefined) return known
      const tag = target.tagName.getText(source)
      const element = ts.isJsxOpeningElement(target) ? target.parent : null
      // What stands between the tags is the children, whatever an object has.
      const between = !!element && element.children.some((child) => !ts.isJsxText(child) || child.text.trim() !== '')
      const takes = takenBy(target)
      const out = []
      const at = new Map()
      // The spread that gave a name, for the names that a spread gave.
      const from = new Map()
      const put = (name, attribute, spread) => {
        const index = at.get(name)
        if (index === undefined) {
          at.set(name, out.length)
          out.push(attribute)
        } else out[index] = attribute
        if (spread) from.set(name, spread)
        else from.delete(name)
      }
      const set = (name, value, label, node, uncertain) => {
        // The key of a row belongs to its list.
        if (name === 'key' || (name === 'children' && between)) return
        if (takes && !takes(name) && !name.includes('-')) return
        if (!ATTRIBUTE_NAME.test(name)) {
          throw fail(
            node,
            `<${tag}>: the key "${name}" of ${label} cannot be written as an attribute.`,
            'A native build gives a tag its attributes by name. Give the object keys that are names.',
          )
        }
        if (uncertain && at.has(name)) {
          const other = from.get(name)
          throw other
            ? fail(
                node,
                `<${tag}>: ${other} and ${label} can both give "${name}", and whether the second object has it is not known when the app is built.`,
                `Give "${name}" by name after the spreads, or make it a key that the object always has.`,
              )
            : fail(
                node,
                `<${tag}>: "${name}" stands before ${label}, and whether the object has "${name}" is not known when the app is built.`,
                `Write "${name}" after the spread if it is to win over the object, or leave it out if the object gives it.`,
              )
        }
        put(name, `${name}={${value}}`, label)
      }
      const give = (expression, label, node) => {
        const object = bare(ts, expression)
        if (ts.isObjectLiteralExpression(object)) {
          for (const property of object.properties) {
            if (ts.isSpreadAssignment(property)) {
              give(property.expression, label, property)
              continue
            }
            if (ts.isShorthandPropertyAssignment(property)) {
              set(property.name.text, property.name.text, label, property, false)
              continue
            }
            // `['a']: 1` has a name when the app is built, `[a]: 1` has not.
            const computed = ts.isPropertyAssignment(property) && ts.isComputedPropertyName(property.name)
            const key = !ts.isPropertyAssignment(property)
              ? null
              : computed
                ? bare(ts, property.name.expression)
                : property.name
            const named =
              !!key && (ts.isStringLiteralLike(key) || ts.isNumericLiteral(key) || (!computed && ts.isIdentifier(key)))
            if (!named) {
              throw fail(
                property,
                `<${tag}>: ${label} has a key that cannot be written out when the app is built.`,
                'A native build gives a tag its attributes by name. Give the object plain keys, or write the attributes out.',
              )
            }
            set(key.text, print(property.initializer), label, property, false)
          }
          return
        }
        if (!isPlainRead(ts, object)) {
          throw fail(
            node,
            `<${tag}>: ${label} is written out as one attribute for each key, and its object would be worked out once for each.`,
            'Keep the object in a constant, a field or a store, and spread that.',
          )
        }
        const { keys, missing } = keysOf(object, label, node)
        const inner = bare(ts, expression)
        const simple =
          ts.isIdentifier(inner) ||
          inner.kind === ts.SyntaxKind.ThisKeyword ||
          ts.isPropertyAccessExpression(inner) ||
          ts.isElementAccessExpression(inner)
        const read = simple ? print(inner) : `(${print(expression)})`
        for (const [name, optional] of keys) {
          const value = IDENTIFIER.test(name)
            ? `${read}${missing ? '?.' : '.'}${name}`
            : `${read}${missing ? '?.' : ''}[${JSON.stringify(name)}]`
          set(name, value, label, node, optional || missing)
        }
      }
      for (const attr of target.attributes.properties) {
        if (ts.isJsxSpreadAttribute(attr)) give(attr.expression, attr.getText(source).replace(/\s+/g, ' '), attr)
        else put(attr.name.getText(source), print(attr))
      }
      let result = out.join(' ')
      // The lines after the tag keep their numbers.
      const [start, end] = spanOf(target)
      const lines = text.slice(start, end).split('\n').length - result.split('\n').length
      if (lines > 0) result += '\n'.repeat(lines)
      done.set(target, result)
      return result
    }
    written.set(file, rewritten(0, text.length, () => true))
  }
  return written
}
