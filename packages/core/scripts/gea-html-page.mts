// A web app's HTML page for a Gea build: the browser builds the document from
// index.html before the first script runs; a Gea program has no page, so this
// turns the page into code that builds the same document.
//
// At build time the page's <body> becomes a typed TypeScript module of
// createElement / setAttribute / appendChild calls, and its stylesheets (inline
// <style> text, local <link rel="stylesheet">) become imports the build's CSS
// handling already compiles. The program parses no HTML when it runs.
//
// The entry imports the generated module first, so the document exists before
// any other module evaluates, as it does in a browser. <script> elements are
// left out: their modules are the program itself.
import fs from 'node:fs'
import path from 'node:path'
import { parse } from 'parse5'
import type { DefaultTreeAdapterMap } from 'parse5'

type ParsedNode = DefaultTreeAdapterMap['node']
type ParsedElement = DefaultTreeAdapterMap['element']
type ParsedParent = DefaultTreeAdapterMap['parentNode']

export interface HtmlPageModule {
  /** The TypeScript that builds the body's children, in document order. */
  readonly module: string
  /** The page's inline <style> text, in document order. */
  readonly css: string
  /** Local stylesheets the page links, as paths relative to the page. */
  readonly stylesheets: readonly string[]
}

export interface HtmlPageOptions {
  /** The import specifier the module uses for the extracted CSS; none when the page has no inline style. */
  readonly cssSpecifier?: string
  /** Rewrites a linked stylesheet's page-relative path into the module's import specifier. */
  readonly stylesheetSpecifier?: (href: string) => string
}

/** Elements whose content is not part of the rendered document. */
const SKIPPED = new Set(['script', 'noscript', 'template'])

const isElement = (node: ParsedNode): node is ParsedElement => 'tagName' in node
const childrenOf = (node: ParsedParent): readonly ParsedNode[] => node.childNodes
const findChild = (parent: ParsedParent, tag: string): ParsedElement | undefined =>
  childrenOf(parent).find((node): node is ParsedElement => isElement(node) && node.tagName === tag)

const literal = (text: string): string => JSON.stringify(text)

/** A local stylesheet href: no scheme, no protocol-relative or data URL. */
const isLocal = (href: string): boolean => href.length > 0 && !/^[a-z][a-z0-9+.-]*:/i.test(href) && !href.startsWith('//')

function textOf(element: ParsedElement): string {
  let text = ''
  for (const child of element.childNodes) if (child.nodeName === '#text' && 'value' in child) text += child.value
  return text
}

export function htmlPageModule(html: string, options: HtmlPageOptions = {}): HtmlPageModule {
  const document = parse(html)
  const root = findChild(document, 'html')
  if (root === undefined) throw new Error('gea-html-page: the page has no <html> element')
  const head = findChild(root, 'head')
  const body = findChild(root, 'body')
  if (body === undefined) throw new Error('gea-html-page: the page has no <body> element')

  const styles: string[] = []
  const stylesheets: string[] = []
  const collectStyles = (parent: ParsedParent): void => {
    for (const node of childrenOf(parent)) {
      if (!isElement(node)) continue
      if (node.tagName === 'style') styles.push(textOf(node))
      else if (node.tagName === 'link') {
        const attr = (name: string): string | undefined => node.attrs.find((a) => a.name === name)?.value
        const rel = (attr('rel') ?? '').toLowerCase().split(/\s+/)
        const href = attr('href')
        if (rel.includes('stylesheet') && href !== undefined && isLocal(href)) stylesheets.push(href)
      } else if (!SKIPPED.has(node.tagName)) collectStyles(node)
    }
  }
  if (head !== undefined) collectStyles(head)
  collectStyles(body)
  const css = styles.join('\n')

  const lines: string[] = []
  let counter = 0
  const build = (parent: ParsedParent, parentName: string): void => {
    for (const node of childrenOf(parent)) {
      if (isElement(node)) {
        if (SKIPPED.has(node.tagName) || node.tagName === 'style' || node.tagName === 'link') continue
        const name = 'e' + counter++
        lines.push(`const ${name} = document.createElement(${literal(node.tagName)})`)
        for (const attr of node.attrs) lines.push(`${name}.setAttribute(${literal(attr.name)}, ${literal(attr.value)})`)
        build(node, name)
        lines.push(`${parentName}.appendChild(${name})`)
      } else if (node.nodeName === '#text' && 'value' in node) {
        lines.push(`${parentName}.appendChild(document.createTextNode(${literal(node.value)}))`)
      }
    }
  }
  // The <body> element's own attributes (class, data-*) belong to document.body.
  for (const attr of body.attrs) lines.push(`document.body.setAttribute(${literal(attr.name)}, ${literal(attr.value)})`)
  build(body, 'document.body')

  const imports = [
    ...(css.length > 0 && options.cssSpecifier !== undefined ? [options.cssSpecifier] : []),
    ...stylesheets.map((href) => options.stylesheetSpecifier?.(href) ?? href)
  ]
  const module = [
    '// Generated by @geastack/core scripts/gea-html-page.mts from the app\'s HTML page. Do not edit.',
    ...imports.map((specifier) => `import ${literal(specifier)}`),
    '',
    ...lines,
    ''
  ].join('\n')
  return { module, css, stylesheets }
}

export interface HtmlPageFiles {
  /** The page to read. */
  readonly html: string
  /** The directory the generated module (html-page.ts) and its CSS (html-page.css) are written to. */
  readonly outDir: string
}

/** Writes html-page.ts (and html-page.css when the page has inline style) for one page; returns the module's path. */
export function writeHtmlPage({ html, outDir }: HtmlPageFiles): string {
  const pageDir = path.dirname(path.resolve(html))
  fs.mkdirSync(outDir, { recursive: true })
  const page = htmlPageModule(fs.readFileSync(html, 'utf8'), {
    cssSpecifier: './html-page.css',
    stylesheetSpecifier: (href) => {
      const file = href.startsWith('/') ? path.join(pageDir, href) : path.resolve(pageDir, href)
      const relative = path.relative(path.resolve(outDir), file).replaceAll('\\', '/')
      return relative.startsWith('.') ? relative : './' + relative
    }
  })
  const modulePath = path.join(outDir, 'html-page.ts')
  const cssPath = path.join(outDir, 'html-page.css')
  if (page.css.length > 0) fs.writeFileSync(cssPath, page.css)
  else fs.rmSync(cssPath, { force: true })
  fs.writeFileSync(modulePath, page.module)
  return modulePath
}

/** A Vite plugin that writes the page's module when the build starts, and rebuilds when the page changes. */
export function geaHtmlPage(files: HtmlPageFiles): { name: string, buildStart(this: { addWatchFile(id: string): void }): void } {
  return {
    name: 'gea-html-page',
    buildStart() {
      this.addWatchFile(path.resolve(files.html))
      writeHtmlPage(files)
    }
  }
}
