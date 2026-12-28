// Tests of files/server.mjs, with a server that is simulated.
import assert from "node:assert/strict";
import {test} from "node:test";

import {applyEvent, follow, mergePatch} from "./files/server.mjs";

test("a merge patch merges, replaces and removes", () => {
  const before = {a: {b: 1, c: 2}, d: [1, 2]};
  assert.deepEqual(mergePatch(before, {a: {b: null, e: 3}, d: [4]}),
                   {a: {c: 2, e: 3}, d: [4]});
  assert.deepEqual(before, {a: {b: 1, c: 2}, d: [1, 2]});
  assert.deepEqual(mergePatch(5, {a: {b: null}}), {a: {}});
  // A key that would change the object's prototype is a key like any other.
  const odd = mergePatch({}, JSON.parse('{"__proto__": {"x": 1}}'));
  assert.equal(odd.x, undefined);
  assert.deepEqual(Object.keys(odd), ["__proto__"]);
});

test("an event changes the value at its path", () => {
  const trees = {cfg: {a: {"b/c": {x: 1}}}, info: {gone: 1}};
  assert.deepEqual(
    applyEvent(trees, {tree: "cfg", path: "/a/b~1c", patch: {y: 2}}).cfg,
    {a: {"b/c": {x: 1, y: 2}}});
  assert.deepEqual(
    applyEvent(trees, {tree: "info", path: "/gone", patch: null}).info, {});
});

test("changes while the trees load are kept, and a lost server is retried",
     async (t) => {
  let retry;
  t.mock.method(globalThis, "setTimeout", (call) => { retry = call; });
  const streams = [];
  globalThis.EventSource = class {
    constructor() { streams.push(this); }
    close() { this.closed = true; }
  };
  let answer;
  const answered = new Promise((resolve) => { answer = resolve; });
  globalThis.fetch = async (path) => {
    await answered;
    return {ok: true, json: async () => ({from: path})};
  };
  const seen = [];
  follow((trees) => seen.push(trees));
  const opened = streams[0].onopen();
  streams[0].onmessage(
    {data: '{"tree": "info", "path": "/early", "patch": 1}'});
  assert.equal(seen.length, 0);
  answer();
  await opened;
  assert.deepEqual(seen[0].info, {from: "/api/v1/info", early: 1});
  streams[0].onmessage(
    {data: '{"tree": "info", "path": "/early", "patch": null}'});
  assert.deepEqual(seen[1].info, {from: "/api/v1/info"});

  streams[0].onerror();
  assert.equal(seen[2], null);
  assert.ok(streams[0].closed);
  retry();
  assert.equal(streams.length, 2);
});
