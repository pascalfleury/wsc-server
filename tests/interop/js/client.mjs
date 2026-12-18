// The upstream JS client, unchanged, in Node: sends one Art-Net universe, OSC
// cues and parameters, and keepalives until it is stopped. Prints each packet
// it receives as JSON.
//
// Usage: node client.mjs <upstream dir> <server port> <Art-Net port> <universe> <hex values> <OSC port>

import { createRequire } from 'node:module';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

const [dir, port, nodePort, universe, hex, oscPort] = process.argv.slice(2);
const load = (path) => import(pathToFileURL(join(dir, path)));
const require = createRequire(join(dir, 'package.json'));

// What a browser has.
Object.assign(globalThis, require('@roamhq/wrtc'), { WebSocket: require('ws') });

const { WscPacket, WscTransport, WscFlags } = await load('WSC/bindings/js/sdk/src/main.js');
const { WscClient } = await load('WSC/implementations/js/client/src/main.js');

const print = (packet) => {
  const body = WscPacket.decode(packet);
  console.log(JSON.stringify({ type: packet.typeName(), status: body.status }));
};
const client = new WscClient(
  '127.0.0.1', Number(port), () => client.startKeepAliveSession(), print, () => {}, () => {},
);
await client.connect();

const osc = {
  flags: new WscFlags(true, true),
  transport: WscTransport.udp(WscTransport.Protocol.OSC, '127.0.0.1', Number(oscPort)),
};
const { CueAction: Cue, ValueType: V } = WscPacket;
const controls = [
  [WscPacket.Type.CONTROL_CUE, { address: 'lighting.cue.42', action: Cue.START }],
  [WscPacket.Type.CONTROL_CUE, { address: 'lighting.cue.300', action: Cue.STOP }],
  [WscPacket.Type.CONTROL_PARAM, { address: 'lighting.layer.2.intensity', valueType: V.F32, value: 0.75 }],
  [WscPacket.Type.CONTROL_PARAM, { address: 'lighting.layer.3.intensity', valueType: V.F64, value: 0.5 }],
  [WscPacket.Type.CONTROL_PARAM, { address: 'lighting.layer.4.intensity', valueType: V.U8, value: 200 }],
  [WscPacket.Type.CONTROL_PARAM, { address: 'lighting.layer.5.intensity', valueType: V.U16, value: 1000 }],
];

// The client drops what it sends before the data channel is open.
setInterval(() => {
  if (!client.peerConnection) return;
  for (const [type, data] of controls) client.send(WscPacket.create(type, data, osc));
  client.send(WscPacket.create(
    WscPacket.Type.STREAM_CHANNELS,
    { universe: Number(universe), startChannel: 1, values: Buffer.from(hex, 'hex') },
    {
      flags: new WscFlags(true, true),
      transport: WscTransport.udp(WscTransport.Protocol.ARTNET, '127.0.0.1', Number(nodePort)),
    },
  ));
}, 100);
