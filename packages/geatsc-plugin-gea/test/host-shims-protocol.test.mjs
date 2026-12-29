import assert from "node:assert/strict";
import test from "node:test";
import { fileURLToPath } from "node:url";
import ts from "typescript";

import { createGeaHostShims } from "../dist/host-shims.js";

test("native touch list getters return arrays of declared TouchPoint values", () => {
  const shims = createGeaHostShims();
  const touchPoint = shims.nativeTypes.TouchPoint;
  assert.ok(shims.nativeNonNullableCarriers.includes(touchPoint));
  for (const name of ["touches", "targetTouches", "changedTouches"]) {
    const row = shims.nativeMemberPropertyGetters[name].find((getter) =>
      getter.receiverTypes.includes("TouchEvent"),
    );
    assert.ok(row);
    assert.equal(row.resultArrayElementDeclaration, "TouchPoint");
    assert.equal(row.returnType, `gea::Ref<gea::ArrayObject<${touchPoint}>>`);
    assert.ok(row.emit.includes(`event.${name}Length`));
  }
  for (const name of ["identifier", "target", "screenX", "screenY", "clientX", "clientY", "pageX", "pageY"]) {
    assert.ok(shims.nativeMemberPropertyGetters[name].some((row) =>
      row.receiverTypes.includes(touchPoint),
    ));
  }
});

test("devicePixelRatio reads the native display scale", () => {
  const declaration = fileURLToPath(
    new URL("../../core/index.d.ts", import.meta.url),
  );
  const program = ts.createProgram([declaration], {
    lib: ["lib.es2022.d.ts"],
    skipLibCheck: true,
    types: [],
  });
  const checker = program.getTypeChecker();
  const source = program.getSourceFile(declaration);
  const symbol = checker.resolveName("devicePixelRatio", source, ts.SymbolFlags.Value, false);
  assert.ok(symbol);
  assert.equal(checker.getTypeOfSymbolAtLocation(symbol, source), checker.getNumberType());
  assert.equal(
    createGeaHostShims().embeddedHostConstants?.devicePixelRatio?.emit,
    "gea::host::Display.getDevicePixelRatio()",
  );
});

test("native animation frames declare integer timestamps while retaining numeric request handles", () => {
  const declaration = fileURLToPath(
    new URL("../../core/index.d.ts", import.meta.url),
  );
  const program = ts.createProgram([declaration], {
    strict: true,
    skipLibCheck: true,
    lib: ["lib.es2022.d.ts"],
  });
  const checker = program.getTypeChecker();
  const source = program.getSourceFile(declaration);
  const symbol = checker.resolveName(
    "requestAnimationFrame",
    source,
    ts.SymbolFlags.Value,
    false,
  );
  const signature = checker
    .getTypeOfSymbolAtLocation(symbol, source)
    .getCallSignatures()[0];
  const callback = checker
    .getTypeOfSymbolAtLocation(signature.parameters[0], source)
    .getCallSignatures()[0];
  const timestamp = checker.getTypeOfSymbolAtLocation(
    callback.parameters[0],
    source,
  );

  assert.equal(timestamp.aliasSymbol?.name, "int");
  assert.ok(checker.isTypeAssignableTo(timestamp, checker.getNumberType()));
  assert.equal(
    checker.getReturnTypeOfSignature(signature).flags & ts.TypeFlags.Number,
    ts.TypeFlags.Number,
  );
});

// A listener parameter declared as any event interface index.d.ts publishes is
// handed the engine's one event struct. `Event` is declared by `onScroll` and by
// `EventTarget.addEventListener(type, listener: (event: Event) => void)`; without
// a carrier it lowered to a synthesized record the runtime listener adapter
// cannot build from a PointerEvent, and the app aborted on the first scroll.
test("every declared event parameter type lowers to the engine event, including Event", () => {
  const definitions = createGeaHostShims();
  for (const name of [
    "Event",
    "PointerEvent",
    "PressEvent",
    "PressEventArgument",
    "TouchEvent",
    "RotaryEvent",
    "WheelEvent",
    "InputEvent",
    "KeyEvent",
  ]) {
    assert.equal(
      definitions.nativeTypes?.[name],
      "gea::framework::events::PointerEvent",
      `${name} must lower to the engine event`,
    );
  }
  for (const member of ["type", "target", "currentTarget"]) {
    const rows = definitions.nativeMemberPropertyGetters?.[member] ?? [];
    assert.ok(
      rows.some((row) => row.receiverTypes?.includes("Event")),
      `Event.${member} must be a native member read`,
    );
  }
  for (const method of ["preventDefault", "stopPropagation"]) {
    const rows = definitions.nativeMemberMethods?.[method] ?? [];
    assert.ok(
      rows.some((row) => row.receiverTypes?.includes("Event")),
      `Event.${method}() must be a native member call`,
    );
  }
});

test("click callbacks receive an event with native methods and explicit numeric press metadata", () => {
  const declaration = fileURLToPath(
    new URL("../../core/index.d.ts", import.meta.url),
  );
  const program = ts.createProgram([declaration], {
    strict: true,
    skipLibCheck: true,
  });
  const checker = program.getTypeChecker();
  const source = program.getSourceFile(declaration);
  const exports = checker.getExportsOfModule(
    checker.getSymbolAtLocation(source),
  );
  const handler = exports.find((symbol) => symbol.name === "PressHandler");
  const signature = checker
    .getDeclaredTypeOfSymbol(handler)
    .getCallSignatures()[0];
  const argument = checker.getTypeOfSymbolAtLocation(
    signature.parameters[0],
    source,
  );

  assert.equal(
    checker.isTypeAssignableTo(argument, checker.getNumberType()),
    false,
    "a click event cannot be used as an arithmetic value",
  );
  for (const method of ["preventDefault", "stopPropagation"]) {
    const property = checker.getPropertyOfType(argument, method);
    assert.equal(
      checker.getTypeOfSymbolAtLocation(property, source).getCallSignatures()
        .length,
      1,
    );
  }
  const definitions = createGeaHostShims();
  for (const member of ["pressId", "pressValue"]) {
    const property = checker.getPropertyOfType(argument, member);
    assert.ok(
      checker.isTypeAssignableTo(
        checker.getTypeOfSymbolAtLocation(property, source),
        checker.getNumberType(),
      ),
    );
    assert.ok(
      definitions.nativeMemberPropertyGetters?.[member]?.some((row) =>
        row.receiverTypes?.includes("PressEvent"),
      ),
    );
  }
  for (const method of ["preventDefault", "stopPropagation"]) {
    assert.ok(
      definitions.nativeMemberMethods?.[method]?.some((row) =>
        row.receiverTypes?.includes("PressEvent"),
      ),
    );
  }
  assert.equal(
    definitions.nativeTypes?.PressEventTarget,
    "gea::framework::events::EventTarget",
  );
});

test("geolocation snapshot operations publish their non-throwing physical contract", () => {
  const definitions = createGeaHostShims();
  for (const namespace of ["Geolocation", "geolocation"]) {
    const methods = definitions.nativeNamespaceMethods?.[namespace];
    assert.equal(
      methods?.currentPosition?.noThrow,
      true,
      `${namespace}.currentPosition must be sealed noThrow`,
    );
    assert.equal(
      methods?.coords?.noThrow,
      true,
      `${namespace}.coords must be sealed noThrow`,
    );
  }
});

test("Profiler cycle clock is present in native and aliased host surfaces", () => {
  const definitions = createGeaHostShims();
  for (const namespace of ["Profiler", "__gea_Profiler"]) {
    assert.equal(
      definitions.hostNamespaceMethods?.[namespace]?.nowCycles,
      "gea::host::Profiler.nowCycles",
    );
    assert.ok(
      definitions.hostNamespaceNoThrowMethods?.[namespace]?.includes(
        "nowCycles",
      ),
    );
    assert.deepEqual(
      definitions.nativeNamespaceMethods?.[namespace]?.nowCycles,
      {
        emit: "gea::host::Profiler.nowCycles({args})",
        returnType: "double",
        noThrow: true,
      },
    );
  }
});

test('event targets expose native attribute reads', () => {
  const method=createGeaHostShims().nativeMemberMethods.getAttribute.find(row=>row.receiverTypes.includes('gea::framework::events::EventTarget'));
  assert.ok(method);
  assert.equal(method.returnType,'std::string');
  assert.ok(method.receiverTypes.includes('PressEventTarget'));
  assert.ok(method.receiverTypes.includes('InputEventTarget'));
  assert.ok(method.emit.includes('std::string({arg0}).c_str()'));
});

test("DOM traversal getters return nullable SDK Nodes and retain the native handle", () => {
  const declaration = fileURLToPath(new URL("../../core/index.d.ts", import.meta.url));
  const program = ts.createProgram([declaration], {strict:true, skipLibCheck:true, lib:["lib.es2022.d.ts"]});
  const checker=program.getTypeChecker(), source=program.getSourceFile(declaration);
  const symbol=checker.getExportsOfModule(checker.getSymbolAtLocation(source)).find(s=>s.name==="Node");
  const node=checker.getDeclaredTypeOfSymbol(symbol);
  const getters = createGeaHostShims().nativeMemberPropertyGetters;
  for (const name of ["firstChild", "previousSibling"]) {
    const result = checker.getTypeOfSymbolAtLocation(checker.getPropertyOfType(node, name), source);
    assert.ok(result.isUnion(), name);
    assert.ok(result.types.some(type => type.flags & ts.TypeFlags.Null), name);
    assert.deepEqual(result.types.filter(type => !(type.flags & ts.TypeFlags.Null)), [node], name);
    const rows = getters[name];
    assert.ok(rows.length > 0, name);
    assert.ok(rows.every(row => row.returnType === "gea::embedded::ui::NodeHandle"), name);
    assert.ok(rows.every(row => row.emit === `({receiver}).${name}Handle()`), name);
  }
});

test("insertBefore states the actual Node return, nullable reference and direct native method", () => {
  const declaration=fileURLToPath(new URL("../../core/index.d.ts",import.meta.url));
  const program=ts.createProgram([declaration],{strict:true,skipLibCheck:true,lib:["lib.es2022.d.ts"]});
  const checker=program.getTypeChecker(),source=program.getSourceFile(declaration);
  const symbol=checker.getExportsOfModule(checker.getSymbolAtLocation(source)).find(s=>s.name==="Node");
  const node=checker.getDeclaredTypeOfSymbol(symbol);
  const method=checker.getTypeOfSymbolAtLocation(checker.getPropertyOfType(node,"insertBefore"),source);
  const signatures=checker.getSignaturesOfType(method,ts.SignatureKind.Call);
  assert.equal(signatures.length,1);
  assert.equal(checker.getReturnTypeOfSignature(signatures[0]),node);
  const reference=checker.getTypeOfSymbolAtLocation(signatures[0].parameters[1],source);
  assert.ok(reference.isUnion()&&reference.types.length===2);
  assert.ok(reference.types.some(type=>type.flags&ts.TypeFlags.Null));
  assert.ok(reference.types.some(type=>type===node));
  const rows=createGeaHostShims().nativeMemberMethods.insertBefore;
  assert.ok(rows.length>0);
  assert.ok(rows.every(row=>row.returnType==="gea::embedded::ui::NodeHandle"));
  assert.ok(rows.every(row=>row.emit==="({receiver}).insertBefore({arg0}, {arg1})"));
});

test("all display imports can request full-frame damage", () => {
  const shims = createGeaHostShims();
  for (const name of ["Display", "display", "__gea_Display"]) {
    assert.equal(shims.hostNamespaceMethods[name].invalidate, "gea::host::Display.invalidate");
    assert.ok(shims.hostNamespaceNoThrowMethods[name].includes("invalidate"));
  }
});
