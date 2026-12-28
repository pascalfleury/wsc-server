"""OSC messages and single Art-Net packets, as their receivers see them."""

import time

from behave import step

import artnet
import osc
import world


def received(context, to, decode):
    """(time, decoded packet) of all the servers sent to the address."""
    return [(d.time, decoded) for d in context.world.capture.datagrams()
            if (d.to, d.port) == to and d.net == 0 and
            d.source not in world.network.NETWORKS.values() and
            (decoded := decode(d.payload)) is not None]


def wait_for(context, to, decode, condition):
    """Until a packet meets the condition; its time."""
    def find():
        return [t for t, p in received(context, to, decode) if condition(p)]
    assert context.world.capture.wait_for(find, world.WAIT), (
        f"it got {[p for _, p in received(context, to, decode)][-20:]}")
    return find()[-1]


@step("{to:To} gets the OSC message {message:Osc}")
def step_osc(context, to, message):
    wait_for(context, to, osc.decode, message.matches)


@step("{to:To} gets the OSC message {message:Osc} {first:g} to {last:g}"
      " seconds later")
def step_osc_later(context, to, message, first, last):
    after = wait_for(context, to, osc.decode,
                     message.matches) - context.world.event
    assert first <= after <= last, f"after {after:.3f} seconds"


@step("{to:To} gets only these OSC messages, in this order")
def step_osc_all(context, to):
    wanted = [osc.Message(row["message"]) for row in context.table]
    context.world.capture.wait_for(
        lambda: len(received(context, to, osc.decode)) >= len(wanted),
        world.WAIT)
    time.sleep(world.QUIET)
    now = [p for _, p in received(context, to, osc.decode)]
    assert len(now) == len(wanted) and all(
        w.matches(p) for w, p in zip(wanted, now)), now


@step("{to:To} gets no OSC message")
def step_osc_none(context, to):
    time.sleep(world.QUIET)
    now = received(context, to, osc.decode)
    assert not now, now


@step("{to:To} gets an ArtTimeCode with {when} and the type {kind:d}")
def step_timecode(context, to, when, kind):
    wait_for(context, to, artnet.timecode,
             lambda packet: packet == (when, kind))


# Rates


def rate(context, to):
    begin, end = context.world.noted["meanwhile"]
    count = len([t for t, _ in received(context, to, osc.decode)
                 if begin <= t <= end])
    return count / (end - begin), 1 / (end - begin)


@step("{to:To} got {least:d} to {most:d} OSC messages a second meanwhile")
def step_osc_rate(context, to, least, most):
    now, one = rate(context, to)
    assert least <= now <= most + one, now


@step("{to:To} got {count:d} OSC messages a second meanwhile")
def step_osc_rate_about(context, to, count):
    now, one = rate(context, to)
    assert abs(now - count) <= (one if count else 0), now


@step("{to:To} gets the cues {first:d} to {last:d} in this order, {gap:g}"
      " seconds apart")
def step_cues(context, to, first, last, gap):
    count = last - first + 1
    context.world.capture.wait_for(
        lambda: len(received(context, to, osc.decode)) >= count, world.WAIT)
    time.sleep(world.QUIET)
    now = received(context, to, osc.decode)
    assert [p[0] for _, p in now] == [
        f"/lighting/cue/{i}/START" for i in range(first, last + 1)], now
    average = (now[-1][0] - now[0][0]) / (count - 1)
    assert gap * 0.95 <= average <= gap * 1.2 + 0.001, average


@step("{to:To} gets the OSC message {message:Osc} before {second}")
def step_osc_before(context, to, message, second):
    wait_for(context, to, osc.decode, lambda p: p[0] == second)
    now = [p for _, p in received(context, to, osc.decode)]
    paths = [p[0] for p in now]
    assert any(message.matches(p) for p in now[:paths.index(second)]), now


# Any datagram


@step("{to:To} gets a packet")
def step_any(context, to):
    wait_for(context, to, bytes, lambda data: True)


@step("{to:To} gets the bytes {data:Bytes}")
def step_bytes(context, to, data):
    wait_for(context, to, bytes, lambda now: now == data)


@step("{to:To} does not get the bytes {data:Bytes}")
def step_no_bytes(context, to, data):
    assert data not in [p for _, p in received(context, to, bytes)]


@step("{to:To} got {count:d} ArtTimeCode")
def step_timecode_count(context, to, count):
    now = [p for _, p in received(context, to, artnet.timecode)]
    assert len(now) == count, now
