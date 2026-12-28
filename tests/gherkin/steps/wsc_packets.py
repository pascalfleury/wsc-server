"""Single WSC packets, their replies, and the connections they use."""

import json
import re
import time

from behave import step

import packets
import world
import wsc


def send(context, name, packet):
    client = context.world.client(name)
    client.mark()
    context.world.event = time.monotonic()
    client.send_raw(packet.encode(packet.id if packet.id is not None else
                                  client.next_id()))
    client.last_id = client.last_id or 1  # it keeps its session alive


@step("client {name:w} sends {packet:Packet}")
def step_send(context, name, packet):
    send(context, name, packet)


@step("client {name:w} sends {count:d} times {packet:Packet}")
def step_send_times(context, name, count, packet):
    for _ in range(count):
        send(context, name, packet)


@step("client {name:w} sends the bytes {data:Bytes}")
def step_send_bytes(context, name, data):
    client = context.world.client(name)
    client.mark()
    context.world.event = time.monotonic()
    client.send_raw(data)


@step("client {name:w} sends an empty message")
def step_send_empty(context, name):
    step_send_bytes(context, name, b"")


@step("client {name:w} sends the text {text}")
def step_send_text(context, name, text):
    client = context.world.client(name)
    client.mark()
    context.world.event = time.monotonic()
    client.send_raw(text.encode(), opcode=1)


@step("client {name:w} gets STATE_ERROR({code:w})")
def step_error(context, name, code):
    now, text = wsc.error_of(context.world.client(name).next_fresh())
    assert now == code, (now, text)


@step('client {name:w} gets STATE_ERROR({code:w}) with the text "{text}"'
      ' {first:g} to {last:g} seconds later')
def step_error_later(context, name, code, text, first, last):
    begin = time.monotonic()
    step_error_text(context, name, code, text)
    assert first <= time.monotonic() - begin <= last, time.monotonic() - begin


@step('client {name:w} gets STATE_ERROR({code:w}) with the text "{text}"')
def step_error_text(context, name, code, text):
    now, message = wsc.error_of(context.world.client(name).next_fresh())
    assert now == code and text in message, (now, message)


@step("client {name:w} gets STATE_ERROR({code:w}) with the id {packet_id:d}")
def step_error_id(context, name, code, packet_id):
    packet = context.world.client(name).next_fresh()
    assert wsc.error_of(packet)[0] == code, wsc.error_of(packet)
    assert packet.id == packet_id, packet


@step("client {name:w} gets STATE_ANSWER({status:w})")
def step_answer(context, name, status):
    now, _, data = wsc.answer_of(context.world.client(name).next_fresh())
    assert now == status, (now, data)


@step("client {name:w} gets STATE_ANSWER({status:w}) with the data {data:Json}")
def step_answer_data(context, name, status, data):
    now = wsc.answer_of(context.world.client(name).next_fresh())
    assert now[:2] == (status, 1) and json.loads(now[2]) == data, now


@step("client {name:w} gets STATE_ANSWER({status:w}) without data")
def step_answer_empty(context, name, status):
    now = wsc.answer_of(context.world.client(name).next_fresh())
    assert now == (status, 0, b""), now


@step("client {name:w} gets STATE_ANSWER({status:w}) for the query {number:d}")
def step_answer_query(context, name, status, number):
    packet = context.world.client(name).next_fresh()
    assert wsc.answer_of(packet)[0] == status, packet
    assert int.from_bytes(packet.payload[:4], "big") == number, packet


@step("client {name:w} gets the bytes {data:Bytes}")
def step_answer_bytes(context, name, data):
    packet = context.world.client(name).next_fresh()
    assert packet, "no reply"
    now = wsc.encode(next(k for k, v in wsc.TYPES.items() if v == packet.type),
                     packet.flags, packet.id, packet.payload, packet.transport)
    assert now == data, now.hex(" ")


@step("client {name:w} gets no answer")
def step_no_answer(context, name):
    time.sleep(world.QUIET)
    fresh = context.world.client(name).fresh()
    assert not fresh, fresh


@step("the packets that client {name:w} got have the ids {ids:Numbers}")
def step_ids(context, name, ids):
    client = context.world.client(name)
    with client.changed:
        client.changed.wait_for(lambda: len(client.packets) >= len(ids),
                                world.WAIT)
        now = [p.id for p in client.packets[:len(ids)]]
    assert now == ids, now


# Connections


@step('client {name:w} opens a WebSocket')
def step_open(context, name):
    context.world.client(name)
    context.world.event = time.monotonic()


@step('client {name:w} opens a WebSocket with the path "{path}"')
def step_open_path(context, name, path):
    context.world.client(name, path)


@step("client {name:w} is still connected")
def step_still(context, name):
    client = context.world.clients[name]
    time.sleep(world.QUIET)
    assert not client.closed


@step("client {name:w} falls silent")
def step_silent(context, name):
    context.world.clients[name].keep_alive = False
    context.world.event = time.monotonic()


@step("the server closes the connection of client {name:w}"
      " {first:g} to {last:g} seconds later")
def step_closes(context, name, first, last):
    client = context.world.clients[name]
    with client.changed:
        assert client.changed.wait_for(lambda: client.closed, last + 1), (
            "it is still open")
    after = time.monotonic() - context.world.event
    assert first <= after <= last, f"after {after:.2f} seconds"


@step("client {name:w} sends only {packet:Packet}, once a second for"
      " {seconds:d} seconds")
def step_send_only(context, name, packet, seconds):
    client = context.world.client(name)
    client.keep_alive = False
    for _ in range(seconds):
        client.send_raw(packet.encode(client.next_id()))
        time.sleep(1)


# Codes


@step("the {kind:Kind} {name} has the code {code}")
def step_code(context, kind, name, code):
    assert packets.CODES[kind][name] == int(code, 0)


# The two matrices


def refused(context, packet_type, protocol, interface, code):
    client = context.world.client("A")
    packet = packets.Packet(f"{packet_type} for {protocol} over {interface}"
                            " with ACK = 1")
    reply = client.ask(packet.kind, packet.flags, packet.payload,
                       packet.transport)
    return reply.type == "STATE_ERROR" and wsc.error_of(reply)[0] == code


@step("{protocol:w} is refused with INCOMPATIBLE_IFACE over every interface"
      " but {interfaces}")
def step_interfaces(context, protocol, interfaces):
    now = {i for i in packets.INTERFACES if not refused(
        context, "STATE_QUERY(DISCOVER)", protocol, i, "INCOMPATIBLE_IFACE")}
    assert now == set(re.split(", ", interfaces)), now


@step("{packet_type:w} is refused with INCOMPATIBLE_PROTOCOL for every"
      " protocol but {protocols}")
def step_protocols(context, packet_type, protocols):
    # The interface is checked first: one that fits is among them.
    now = {p for p in packets.PROTOCOLS if not any(
        refused(context, packet_type, p, i, "INCOMPATIBLE_PROTOCOL")
        for i in packets.INTERFACES)}
    assert now == set(re.split(", ", protocols)), now


@step("{packet_type:w} is refused with INCOMPATIBLE_PROTOCOL for no protocol")
def step_all_protocols(context, packet_type):
    step_protocols(context, packet_type, ", ".join(packets.PROTOCOLS))


@step("client {name:w} sends a CONTROL_CUE whose address has {count:d}"
      " segments")
def step_long_address(context, name, count):
    packet = packets.Packet("CONTROL_CUE")
    packet.payload = (packets.sized(bytes([0x02]) * count + b"\0") +
                      bytes([packets.ACTIONS["START"]]))
    send(context, name, packet)
