// The server's trees, kept current (docs/CONFIG.org, "Change stream").

const TREES = ["cfg", "state", "info"];
const RETRY_MS = 2000;

const isObject = (value) =>
  value !== null && typeof value === "object" && !Array.isArray(value);

// JSON Merge Patch (RFC 7386); returns the new value, changes no argument.
export function mergePatch(target, patch) {
  if (!isObject(patch)) return patch;
  const entries = new Map(isObject(target) ? Object.entries(target) : []);
  for (const [key, value] of Object.entries(patch)) {
    if (value === null) entries.delete(key);
    else entries.set(key, mergePatch(entries.get(key), value));
  }
  return Object.fromEntries(entries);
}

// `trees` after an event of the change stream.
export function applyEvent(trees, {tree, path, patch}) {
  const keys = path.split("/").slice(1).map(
    (key) => key.replaceAll("~1", "/").replaceAll("~0", "~"));
  const whole = keys.reduceRight((inner, key) => ({[key]: inner}), patch);
  return {...trees, [tree]: mergePatch(trees[tree], whole)};
}

async function load(tree) {
  const response = await fetch(`/api/v1/${tree}`);
  if (!response.ok) throw new Error(`${tree}: ${response.status}`);
  return [tree, await response.json()];
}

// Calls `onChange` with {cfg, state, info} now and after each change, and
// with null while the server does not answer. Goes on until the page ends.
export function follow(onChange) {
  const stream = new EventSource("/api/v1/events");
  let trees = null;
  let early = [];  // events that came before the trees
  let failed = false;
  const fail = () => {
    if (failed) return;
    failed = true;
    stream.close();
    onChange(null);
    setTimeout(() => follow(onChange), RETRY_MS);
  };
  // The stream first, then the trees: so no change is missed between them.
  stream.onopen = async () => {
    try {
      const loaded = Object.fromEntries(await Promise.all(TREES.map(load)));
      if (failed) return;
      trees = early.reduce(applyEvent, loaded);
      early = [];
      onChange(trees);
    } catch {
      fail();
    }
  };
  stream.onmessage = ({data}) => {
    const event = JSON.parse(data);
    if (trees === null) {
      early.push(event);
      return;
    }
    trees = applyEvent(trees, event);
    onChange(trees);
  };
  // Also when the server ends the stream because this page was too slow.
  stream.onerror = fail;
}
