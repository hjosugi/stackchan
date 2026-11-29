import assert from "node:assert/strict";
import test from "node:test";
import { onContextCreated } from "./mod.ts";

test("drawer selects and clears the concentration light on successive taps", () => {
  let button;
  const events = [];
  const robot = {
    lighting: { lightOn: (...args) => events.push(args), lightOff: name => events.push([name]) },
    ui: { drawer: { addDrawerButton: value => { button = value; } },
      closeDrawer: () => events.push("close"), showBalloon: text => events.push(text) },
  };
  onContextCreated(robot);
  assert.equal(events.length, 0);
  button.callback(robot);
  button.callback(robot);
  assert.deepEqual(events, ["close", ["head", 0, 48, 28], "集中しています", "close", ["head"], "休憩中です"]);
});
