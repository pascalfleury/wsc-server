"""Several servers: next hops and peers, real ones and simulated ones."""

import json
import re
import struct
import time

from behave import step

import network
import packets
import world
import wsc
from peers import Peer

# Real servers


@step("server {name:w} is there too")
def step_server(context, name):
    context.world.configure(name)


@step("server {name:w} has the ID {server_id}")
def step_server_id(context, name, server_id):
    server = context.world.configure(name)
    (server.state / "server-id").write_text(server_id + "\n")


@step("server {name:w} stops")
def step_server_stops(context, name):
    context.world.servers[name].stop()


@step('"{path:Path}" of server {name:w} has {count:d} entries')
def step_entries_of(context, path, name, count):
    context.world.start()
    server = context.world.servers[name]
    world.eventually(lambda: len(server.value(path)) == count,
                     lambda: f"{path} is {server.value(path)}")


@step("{output:Output} gets {levels:Levels} from server {name:w}")
def step_gets_from(context, output, levels, name):
    sent = [p.levels for p in from_server(context, output, name)]
    if not sent or not levels.match(sent[-1]):
        assert context.world.capture.wait_for(
            lambda: any(levels.match(p.levels) for p in
                        from_server(context, output, name)[-1:]),
            world.WAIT), from_server(context, output, name)[-1:]


@step("server {name:w} sends nothing to {output:Output}")
def step_sends_nothing(context, name, output):
    time.sleep(world.QUIET)
    assert not from_server(context, output, name)


def from_server(context, output, name):
    net = 1 if output.to[0].startswith("10.1.") else 0
    address = context.world.servers[name].address.split(".")
    address[1] = str(net)
    return context.world.sent(output, net, ".".join(address))


# A simulated next hop


@step("the server has a next hop")
def step_hop(context):
    hop = wsc.NextHop(network.HERE)
    context.world.next_hop = hop
    context.world.on_end(hop.close)
    context.world.set("/outputs/wsc/next", hop.url)


@step("the server passes Art-Net on to a next hop")
def step_art_net_hop(context):
    step_hop(context)
    context.world.set("/outputs/artnet/enabled", False)


def reply_of(text):
    """What a NextHop sends back for "STATE_ANSWER(SUCCESS)",
    "STATE_ANSWER(PARTIAL) with the data [1]" and so on."""
    kind, name, what, value = re.fullmatch(
        r"(STATE_\w+)\((\w+)\)(?: with the (data|text) (.*))?", text).groups()
    data = value.encode() if what == "data" else (value or '""')[1:-1].encode()
    if kind == "STATE_ERROR":
        return packets.TYPES[kind], struct.pack(
            "!HH", packets.CODES["error"][name], len(data)) + data + b"\0\2{}"
    return wsc.STATE_ANSWER, struct.pack(
        "!BBH", wsc.STATUSES.index(name), 1 if data else 0, len(data)) + data


@step("the next hop replies {reply}")
def step_hop_replies(context, reply):
    context.world.next_hop.reply = reply_of(reply)


@step("client {name:w} gets {reply} for the id {packet_id:d}")
def step_gets_reply(context, name, reply, packet_id):
    kind, payload = reply_of(reply)
    now = context.world.client(name).next_fresh()
    assert now, "no reply"
    if kind == wsc.STATE_ANSWER:
        payload = struct.pack("!I", packet_id) + payload
    else:
        assert now.id == packet_id, now
    assert (now.type, now.payload) == (wsc.TYPES[kind], payload), now


@step("the next hop answers nothing")
def step_hop_silent(context):
    context.world.next_hop.is_silent = True


@step("the next hop stops reading")
def step_hop_stops_reading(context):
    context.world.next_hop.reads.clear()


@step("the next hop takes connections, but does not open the WebSocket")
def step_hop_half(context):
    context.world.next_hop.shakes_hands = False


@step("the next hop refuses all connections")
def step_hop_refuses(context):
    hop = context.world.next_hop
    hop.refuses = True
    hop.disconnect()


@step("the next hop sends feedback")
def step_hop_feedback(context):
    data = json.dumps({"source": "osc", "path": "/a"}).encode()
    context.world.next_hop.send(wsc.encode(
        wsc.STATE_ANSWER, 0, 1, struct.pack("!IBBH", 0, 0, 1, len(data)) +
        data))


def wait_for_packet(hop):
    with hop.changed:
        assert hop.changed.wait_for(lambda: hop.packets, world.WAIT), (
            "it got nothing")
        return hop.packets[-1]


@step("the next hop gets {kind:Type}")
def step_hop_gets_type(context, kind):
    packet = wait_for_packet(context.world.next_hop)
    assert packet.type == kind, packet


@step("the next hop gets nothing")
def step_hop_gets_nothing(context):
    time.sleep(world.QUIET)
    assert not context.world.next_hop.packets, context.world.next_hop.packets


@step("the next hop gets STREAM_CHANNELS for Art-Net Port-Address {universe:d}"
      " with {levels:Levels} from channel 1 and the parameter"
      " PRIORITY {priority:d}")
def step_hop_gets(context, universe, levels, priority):
    packet = wait_for_packet(context.world.next_hop)
    assert packet.type == "STREAM_CHANNELS", packet
    assert struct.unpack_from("!HHH", packet.payload) == (universe, 1, 512)
    assert levels.match(packet.payload[6:]), packet
    assert packet.transport[:2] == bytes([wsc.ART_NET, wsc.UDP]), packet
    assert packet.transport.endswith(
        bytes([1, wsc.PRIORITY, 1, priority])), packet


@step("the next hop gets only STREAM_CHANNELS")
def step_hop_gets_only(context):
    hop = context.world.next_hop
    wait_for_packet(hop)
    time.sleep(world.QUIET)
    assert {p.type for p in hop.packets} == {"STREAM_CHANNELS"}, hop.packets


@step("the next hop has had {count:d} connections")
def step_hop_connections(context, count):
    hop = context.world.next_hop
    assert len(hop.attempts) == count, len(hop.attempts)


@step('the path of the connection to the next hop is "{path}" and the server\'s'
      ' ID')
def step_hop_path(context, path):
    server_id = context.world.server.value("/info/server/id")
    assert context.world.next_hop.paths == [path + server_id], (
        context.world.next_hop.paths)


@step("the next hop got a keepalive every {least:g} to {most:g} seconds")
def step_hop_keepalives(context, least, most):
    check_gaps(context.world.next_hop.keepalives, least, most)


def check_gaps(times, least, most):
    """`times`: the first is left out, it depends on when it all began."""
    gaps = [b - a for a, b in zip(times[1:], times[2:])]
    assert gaps and all(least - 0.05 <= g <= most for g in gaps), gaps


@step("client {name:w} sends {packet:Packet} again and again, for {seconds:g}"
      " seconds")
def step_send_again(context, name, packet, seconds):
    client = context.world.client(name)
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        client.send_raw(packet.encode(client.next_id()))
        time.sleep(0.02)


@step("the server tried to connect to the next hop with pauses of"
      " {pauses:Numbers} seconds")
def step_hop_pauses(context, pauses):
    times = context.world.next_hop.attempts
    now = [b - a for a, b in zip(times, times[1:])]
    assert len(now) == len(pauses) and all(
        p <= n <= p + 0.3 for p, n in zip(pauses, now)), now


@step("client {name:w} is a server whose packets have passed {count:d}"
      " servers")
def step_via(context, name, count):
    context.world.client(name, "/ws?via=" + ",".join(
        f"00000000-0000-4000-8000-{i:012}" for i in range(count)))


# Simulated peers


def add_peer(context, *args, **kwargs):
    peer = Peer(*args, **kwargs)
    context.world.on_end(peer.close)
    context.world.peers.append(peer)
    context.world.set("/outputs/wsc/peers",
                      [p.address for p in context.world.peers])
    return peer


@step("a peer that says {placement:Json}")
def step_peer(context, placement):
    add_peer(context, placement)


@step("a peer that says a placement of {size:d} bytes")
def step_peer_large(context, size):
    add_peer(context, {"id": "x", "port": 4600, "more": "x" * size})


@step("a peer that does not answer")
def step_peer_silent(context):
    add_peer(context, silent=True)


@step("a peer that sends 1 byte each {seconds:g} seconds")
def step_peer_drips(context, seconds):
    add_peer(context, {"id": "x", "port": 4600}, drip=seconds)


@step("a peer that answers with the status {status:d}")
def step_peer_status(context, status):
    add_peer(context, {"error": {}, "port": 4600}, status=status)


@step("a peer with the USB DMX interface {usb} that plays the universes"
      " {universes:Numbers}")
def step_peer_usb(context, usb, universes):
    number = len(context.world.peers) + 1
    add_peer(context, {"id": f"peer {number}", "outputs": [], "networks": [],
                       "dongles": [{"usb": usb, "universes": universes}]})


@step("the peer was asked every {least:g} to {most:g} seconds")
def step_peer_asked(context, least, most):
    check_gaps(context.world.peers[-1].requests, least, most)


@step("peer {number:d} replies {reply}")
def step_peer_replies(context, number, reply):
    context.world.peers[number - 1].link.reply = reply_of(reply)


@step("peer {number:d} gets {kind:Type}")
def step_peer_gets(context, number, kind):
    packet = wait_for_packet(context.world.peers[number - 1].link)
    assert packet.type == kind, packet


@step("peer {number:d} gets nothing")
def step_peer_gets_nothing(context, number):
    time.sleep(world.QUIET)
    now = context.world.peers[number - 1].link.packets
    assert not now, now


@step("client {name:w} is a peer of the server")
def step_from_peer(context, name):
    context.world.client(
        name, "/ws?via=00000000-0000-4000-8000-000000000001&peer=1")


@step('"/info/peers" has the placement of server {name:w}')
def step_placement_of(context, name):
    server = context.world.server
    wanted = context.world.servers[name].value("/info/placement")
    world.eventually(lambda: wanted in server.value("/info/peers"),
                     lambda: server.value("/info/peers"), 2 * world.WAIT)


@step('"/info/placement" has the server\'s ID and {rest:Json}')
def step_placement(context, rest):
    server = context.world.server
    now = server.value("/info/placement")
    assert now == {"id": server.value("/info/server/id"), **rest}, now
