"""WSC clients that send to the server, and the next hop that gets from it."""

import time

from behave import step

import packets
import world
import wsc


def channels(output, levels, priority=100):
    return wsc.channels(
        wsc.SACN if output.sacn else wsc.ART_NET, output.universe,
        levels.values, priority, output.unicast, levels.first)


def ask(context, name, packet, kind=wsc.STREAM_CHANNELS):
    client = context.world.client(name)
    context.world.event = time.monotonic()
    return client.ask(kind, *packet)


def expect_success(reply):
    status, _, data = wsc.answer_of(reply)
    assert status == "SUCCESS", (status, data)


@step("client {name:w} sends {output:Output} with {levels:Levels}")
@step("client {name:w} can send {output:Output} with {levels:Levels}")
def step_send(context, name, output, levels):
    expect_success(ask(context, name, channels(output, levels)))


@step("client {name:w} sends {output:Output} with {levels:Levels}"
      " and the priority {priority:d}")
def step_send_priority(context, name, output, levels, priority):
    expect_success(ask(context, name, channels(output, levels, priority)))


@step("client {name:w} gets STATE_ERROR({code:w}) when it sends"
      " {output:Output} with {levels:Levels}")
def step_send_refused(context, name, code, output, levels):
    now, message = wsc.error_of(ask(context, name, channels(output, levels)))
    assert now == code, (now, message)


@step("client {name:w} sends {output:Output} with a new level each"
      " {interval:g} seconds, for {seconds:g} seconds")
def step_send_often(context, name, output, interval, seconds):
    begin = time.monotonic()
    level = 0
    while time.monotonic() < begin + seconds:
        level = level % 255 + 1
        levels = world.Levels(f"level {level}")
        expect_success(ask(context, name, channels(output, levels)))
        time.sleep(interval)
    context.world.noted["last level"] = levels
    context.world.noted["meanwhile"] = begin, time.monotonic()


@step("client {name:w} moves {address} at {to:To} for {seconds:d} seconds,"
      " with {rate:d} values a second")
def step_move(context, name, address, to, seconds, rate):
    """Up to the value 1."""
    client = context.world.client(name)
    begin = time.monotonic()
    count = seconds * rate
    for i in range(1, count + 1):
        packet = packets.Packet(
            f"CONTROL_PARAM({address} = F32 {i / count}) for OSC over UDP at"
            f" {to[0]}:{to[1]}")
        client.send_raw(packet.encode(client.next_id()))
        time.sleep(max(0, begin + i / rate - time.monotonic()))
    context.world.noted["meanwhile"] = begin, time.monotonic()


@step("client {name:w} sends the cues {first:d} to {last:d} to {to:To} at the"
      " same time")
def step_cues(context, name, first, last, to):
    client = context.world.client(name)
    client.mark()
    for i in range(first, last + 1):
        packet = packets.Packet(
            f"CONTROL_CUE(lighting.cue.{i} START) for OSC over UDP at"
            f" {to[0]}:{to[1]}")
        client.send_raw(packet.encode(client.next_id()))


@step("client {name:w} disconnects")
def step_disconnect(context, name):
    context.world.clients.pop(name).close()
    context.world.event = time.monotonic()


@step("the connection of client {name:w} is closed")
def step_closed(context, name):
    client = context.world.clients[name]
    with client.changed:
        assert client.changed.wait_for(lambda: client.closed, world.WAIT)


# Many connections


def try_to_connect(context, path="/ws"):
    """A client with a session, or None when the server does not want it."""
    try:
        client = wsc.Client(context.world.server.address, path=path)
    except (OSError, AssertionError, StopIteration):
        return None
    context.world.on_end(client.close)
    try:
        if client.reply(client.send(wsc.STATE_QUERY, 0, b"\0\0\0"), 2):
            return client
    except OSError:
        pass
    return None


@step("{count:d} more WSC clients are connected")
def step_many(context, count):
    crowd = [try_to_connect(context) for _ in range(count)]
    assert all(crowd), crowd
    context.world.noted["crowd"] = crowd


@step("the {count:d} more WSC clients are still connected")
def step_many_still(context, count):
    crowd = context.world.noted["crowd"]
    assert len(crowd) == count
    for client in crowd:
        expect_success(client.ask(wsc.STATE_QUERY, 0, b"\0\0\0"))


@step("no other WSC client can connect")
def step_no_other(context):
    assert try_to_connect(context) is None


@step('no WSC client can connect with the path "{path}"')
def step_no_path(context, path):
    assert try_to_connect(context, path) is None


@step("one more WSC client can connect")
def step_one_more(context):
    world.eventually(lambda: try_to_connect(context), "it cannot connect")


@step("{count:d} of these WSC clients disconnect")
@step("{count:d} of these WSC clients disconnects")
def step_some_leave(context, count):
    for _ in range(count):
        context.world.noted["crowd"].pop().close()
    time.sleep(world.QUIET)


# Exclusive ranges


@step("universe {universe:d} of the {output:w} output has the exclusive range"
      " {first:d} to {last:d} with on_loss {on_loss:Json}")
def step_range(context, universe, output, first, last, on_loss):
    entry = {"first": first, "last": last, "merge": "exclusive",
             "on_loss": on_loss}
    if on_loss == "safe_value":
        entry["safe_value"] = [0] * (last - first + 1)
    context.world.set(f"/outputs/{output.lower()}/ranges/{universe}", [entry])


@step("universe {universe:d} of the {output:w} output has the exclusive range"
      ' {first:d} to {last:d} with on_loss "safe_value" and the safe level'
      " {level:d}")
def step_safe_range(context, universe, output, first, last, level):
    context.world.set(f"/outputs/{output.lower()}/ranges/{universe}", [{
        "first": first, "last": last, "merge": "exclusive",
        "on_loss": "safe_value",
        "safe_value": [level] * (last - first + 1)}])


@step("the sACN range {first:d} to {last:d} of universe {universe:d} by"
      " multicast is locked")
def step_locked(context, first, last, universe):
    server = context.world.server
    output = world.Output(f"sACN universe {universe} by multicast")
    levels = world.Levels(f"level 77 in the channels {first} to {last}")
    step_send(context, "Owner", output, levels)
    step_disconnect(context, "Owner")
    key = f"{universe}:{first}-{last}@{output.to[0]}:{output.to[1]}"
    world.eventually(
        lambda: key in server.get("/state/outputs/sacn/locks"),
        lambda: f"no {key} in {server.get('/state/outputs/sacn/locks')}")
