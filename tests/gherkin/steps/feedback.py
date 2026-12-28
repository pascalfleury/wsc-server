"""Messages from devices, and the feedback that the clients get for them."""

import json
import re
import socket
import time

from behave import step

import network
import osc
import world
import wsc


@step("client {name:w} is connected")
def step_connected(context, name):
    ready(context.world.client(name))


@step("client {name:w} is connected from {address}")
def step_connected_from(context, name, address):
    """Over the network of this address."""
    ready(context.world.client(name, source=address))


def ready(client):
    """The answer shows that the server has the session."""
    wsc.answer_of(client.ask(wsc.STATE_QUERY, 0, b"\0\0\0"))


# Devices


def device_sends(context, port, *datagrams, source=network.HERE, pause=0):
    context.world.start()
    server = context.world.servers["A"].address
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind((source, 0))
        begin = time.monotonic()
        for i, data in enumerate(datagrams):
            time.sleep(max(0, begin + i * pause - time.monotonic()))
            sock.sendto(data, (server, port))
        context.world.noted["rate"] = (begin, time.monotonic())


@step("a device sends the OSC message {message:Osc} to port {port:d}")
def step_sends(context, message, port):
    device_sends(context, port, message.encode())


@step("a device at {source} sends the OSC message {message:Osc} to port"
      " {port:d}")
def step_sends_from(context, source, message, port):
    device_sends(context, port, message.encode(), source=source)


@step("a device sends {count:d} times the OSC message {message:Osc} to port"
      " {port:d}")
def step_sends_times(context, count, message, port):
    device_sends(context, port, *[message.encode()] * count, pause=0.0005)


@step("a device sends the bytes {data:Bytes} to port {port:d}")
def step_sends_bytes(context, data, port):
    device_sends(context, port, data)


@step("a device sends an OSC message of {size:d} bytes to port {port:d}")
def step_sends_large(context, size, port):
    data = osc.encode("/a", "s", "x" * (size - 9))
    assert len(data) == size, len(data)
    device_sends(context, port, data)


@step("a device sends to port {port:d} an OSC bundle with")
def step_sends_bundle(context, port):
    device_sends(context, port, osc.bundle(
        *(osc.Message(row["message"]).encode() for row in context.table)))


@step("a device sends to port {port:d} the OSC message {message:Osc} inside"
      " of {depth:d} bundles")
def step_sends_nested(context, port, message, depth):
    data = message.encode()
    for _ in range(depth):
        data = osc.bundle(data)
    device_sends(context, port, data)


@step("a device sends the values {first:d} to {last:d} of the OSC message"
      " {path} to port {port:d}, {rate:d} a second")
def step_sends_values(context, first, last, path, port, rate):
    device_sends(context, port, *(osc.encode(path, "i", value)
                                  for value in range(first, last + 1)),
                 pause=1 / rate)


@step("a device sends the OSC cues {first:d} to {last:d} to port {port:d},"
      " {rate:d} a second")
def step_sends_cues(context, first, last, port, rate):
    device_sends(context, port, *(osc.encode(f"/lighting/cue/{i}/START")
                                  for i in range(first, last + 1)),
                 pause=1 / rate)


@step("a device sends the OSC cues {first:d} to {last:d} to port {port:d},"
      " {rate:d} a second, with a text of {size:d} characters")
def step_sends_large_cues(context, first, last, port, rate, size):
    device_sends(context, port, *(
        osc.encode(f"/lighting/cue/{i}/START", "s", "x" * size)
        for i in range(first, last + 1)), pause=1 / rate)


@step("an sACN source announces the universes {universes:Numbers}")
def step_announces(context, universes):
    context.world.start()
    source = context.world.console("sACN")
    source.announce(universes)


# Clients


def wait_for(client, condition, seconds=world.WAIT):
    """Until the feedback so far meets the condition."""
    with client.changed:
        assert client.changed.wait_for(lambda: condition(client.feedback()),
                                       seconds), client.feedback()[-20:]


@step("client {name:w} gets the feedback {wanted:Json}")
def step_gets(context, name, wanted):
    wait_for(context.world.client(name), lambda now: wanted in now)


@step('client {name:w} gets feedback with the source "{source}"')
def step_gets_source(context, name, source):
    wait_for(context.world.client(name),
             lambda now: any(f["source"] == source for f in now))


@step('client {name:w} gets the only entry of "{path:Path}" as feedback, with'
      ' the name "{label}"')
def step_gets_entry(context, name, path, label):
    client = context.world.client(name)
    server = context.world.server

    def came():
        entries = server.value(path)
        return len(entries) == 1 and entries[0]["name"] == label and {
            "source": path.split("/")[2], "id": entries[0]["id"],
            "value": entries[0]} in client.feedback()
    world.eventually(came, lambda: (server.value(path), client.feedback()))


@step("client {name:w} gets only this feedback, in this order")
def step_gets_all(context, name):
    wanted = [json.loads(row["feedback"]) for row in context.table]
    client = context.world.client(name)
    wait_for(client, lambda now: len(now) >= len(wanted))
    time.sleep(world.QUIET)
    assert client.feedback() == wanted, client.feedback()


@step("client {name:w} gets no feedback")
def step_gets_none(context, name):
    client = context.world.client(name)
    time.sleep(world.QUIET)
    assert not client.feedback(), client.feedback()


@step("client {name:w} gets feedback {count:d} times")
def step_gets_times(context, name, count):
    step_gets_about(context, name, count, count)


@step("client {name:w} gets feedback {least:d} to {most:d} times")
def step_gets_about(context, name, least, most):
    client = context.world.client(name)
    wait_for(client, lambda now: len(now) >= least)
    time.sleep(world.QUIET)
    assert least <= len(client.feedback()) <= most, len(client.feedback())


@step("client {name:w} gets feedback whose payload is {data:Bytes} and the"
      " text {text}")
def step_gets_payload(context, name, data, text):
    client = context.world.client(name)
    wait_for(client, lambda now: now)
    now = next(p.payload for p in client.packets
               if p.type == "STATE_ANSWER" and p.payload[:4] == bytes(4))
    assert now == data + text.encode(), now


@step("client {name:w} gets the value {value:d} of {path} last")
def step_gets_last(context, name, value, path):
    client = context.world.client(name)
    wait_for(client, lambda now: now and now[-1]["path"] == path and
             now[-1]["value"] == value)


@step("client {name:w} got {least:d} to {most:d} values a second")
def step_got_rate(context, name, least, most):
    begin, end = context.world.noted["rate"]
    now = len(context.world.client(name).feedback()) / (end - begin)
    assert least <= now <= most, now


def cues(client):
    return [int(re.fullmatch(r"lighting\.cue\.(\d+)", f["address"])[1])
            for f in client.feedback()]


@step("client {name:w} gets the OSC cues {first:d} to {last:d} as feedback,"
      " in this order")
def step_gets_cues(context, name, first, last):
    client = context.world.client(name)
    wanted = list(range(first, last + 1))
    wait_for(client, lambda now: len(now) >= len(wanted), 2 * world.WAIT)
    assert cues(client) == wanted, cues(client)


@step("client {name:w} gets fewer than {count:d} OSC cues as feedback, in"
      " order")
def step_gets_fewer(context, name, count):
    client = context.world.client(name)
    wait_for(client, lambda now: now)
    before = -1
    while len(client.packets) > before:  # until nothing more comes
        before = len(client.packets)
        time.sleep(world.QUIET)
    now = cues(client)
    assert now == sorted(set(now)) and len(now) < count, len(now)


@step("client {name:w} stops reading")
def step_stops_reading(context, name):
    context.world.client(name).reads.clear()


@step("client {name:w} reads again")
def step_reads_again(context, name):
    context.world.client(name).reads.set()
