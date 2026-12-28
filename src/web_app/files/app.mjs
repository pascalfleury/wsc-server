import {follow} from "./server.mjs";

const byId = (id) => document.getElementById(id);

// Names and values come from the network: only ever as text, never as HTML.
function element(tag, text) {
  const node = document.createElement(tag);
  node.textContent = text;
  return node;
}

function show(trees) {
  byId("connection").textContent =
    trees ? "Connected" : "The server does not answer. Trying again…";
  byId("content").hidden = !trees;
  if (!trees) return;
  const {server, config} = trees.info;
  document.title = byId("name").textContent = server.name;
  byId("server").replaceChildren(...[
    ["Version", server.version],
    ["ID", server.id],
    ["WebSocket port", server.port],
    ["API port", server.api_port],
    ["Running since", new Date(server.started).toLocaleString()],
  ].flatMap(([label, value]) => [element("dt", label), element("dd", value)]));
  const pending = config.pending_restart.map(({path}) => element("li", path));
  byId("pending").replaceChildren(
    ...(pending.length ? pending : [element("li", "Nothing")]));
}

follow(show);
