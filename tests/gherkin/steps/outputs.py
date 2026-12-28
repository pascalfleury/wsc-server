"""What the devices behind the servers get."""

import time
import uuid

from behave import step

import world


@step("{output:Output} gets {levels:Levels}")
def step_gets(context, output, levels):
    context.world.wait_for_levels(output, levels)


@step("{output:Output} gets {levels:Levels} with the priority {priority:d}")
def step_gets_priority(context, output, levels, priority):
    packet = context.world.wait_for_levels(output, levels)
    assert packet.priority == priority, packet.priority


@step("{output:Output} gets {levels:Levels}"
      " {first:g} to {last:g} seconds later")
def step_gets_later(context, output, levels, first, last):
    packet = context.world.wait_for_levels(output, levels, world.WAIT)
    after = packet.time - context.world.event
    assert first <= after <= last, f"after {after:.3f} seconds"


@step("{output:Output} stays at {levels:Levels}")
def step_stays(context, output, levels):
    context.world.check_levels_stay(output, levels)


@step("the servers send nothing to any sACN or Art-Net universe")
def step_nothing(context):
    context.world.start()
    time.sleep(world.QUIET)
    for datagram in context.world.capture.datagrams():
        if datagram.source == world.network.HERE:
            continue
        assert world.e131.decode(datagram.payload) is None, datagram
        assert datagram.payload[:10] != b"Art-Net\0\x00\x50", datagram


@step("{output:Output} ends with Stream_Terminated")
def step_terminated(context, output):
    def ended():
        sent = context.world.sent(output)
        return bool(sent) and sent[-1].options & world.e131.TERMINATED
    assert context.world.capture.wait_for(ended, world.WAIT)
    count = len([p for p in context.world.sent(output)
                 if not p.options & world.e131.TERMINATED])
    time.sleep(1.5)  # longer than between two repeats
    assert count == len([p for p in context.world.sent(output)
                         if not p.options & world.e131.TERMINATED])


@step("{output:Output} is still sent with {levels:Levels}")
def step_still_sent(context, output, levels):
    count = len(context.world.sent(output))
    context.world.check_levels_stay(output, levels, 1.5)
    assert len(context.world.sent(output)) > count, "nothing is sent any more"


REPEAT = 1.5  # longer than between two repeats of a universe


def number_of(net):
    return list(world.network.NETWORKS).index(net)


@step("the network {net} gets {output:Output}")
def step_network_gets(context, net, output):
    begin = time.monotonic() - 0.3  # the answer to the step before counts
    assert context.world.capture.wait_for(
        lambda: any(p.time >= begin
                    for p in context.world.sent(output, number_of(net))),
        world.WAIT), "it gets nothing"


@step("the network {net} gets {output:Output} from {address}")
def step_network_gets_from(context, net, output, address):
    assert context.world.capture.wait_for(
        lambda: context.world.sent(output, number_of(net), address),
        world.WAIT), "it gets nothing"


@step("the network {net} gets no {output:Output}")
def step_network_gets_no(context, net, output):
    before = len(context.world.sent(output, number_of(net)))
    time.sleep(REPEAT)
    more = context.world.sent(output, number_of(net))[before:]
    assert not more, f"{len(more)} packets"


@step("nothing is sent to {output:Output}")
def step_nothing_to(context, output):
    time.sleep(world.QUIET)
    assert not context.world.sent(output)


@step("nothing more is sent to {output:Output}")
def step_nothing_more_to(context, output):
    before = len(context.world.sent(output))
    time.sleep(REPEAT)
    more = context.world.sent(output)[before:]
    assert not more, f"{len(more)} packets"


@step('{output:Output} has the CID that is the UUID of "{name}" in the'
      " namespace of {space}")
def step_cid(context, output, name, space):
    assert context.world.capture.wait_for(
        lambda: context.world.sent(output), world.WAIT)
    now = context.world.sent(output)[-1].cid
    assert now == uuid.uuid5(uuid.UUID(space), name), now


@step("{output:Output} gets {count:d} channels")
def step_channels(context, output, count):
    def last():
        sent = context.world.sent(output)
        return len(sent[-1].levels) if sent else None
    assert context.world.capture.wait_for(
        lambda: last() == count, world.WAIT), f"it has {last()}"


@step("{output:Output} got {count:d} packets with Stream_Terminated")
def step_terminated_count(context, output, count):
    now = len([p for p in context.world.sent(output)
               if p.options & world.e131.TERMINATED])
    assert now == count, now


# Rates. "Meanwhile" is the time of the last step that took a while.


def meanwhile(context, times):
    begin, end = context.world.noted["meanwhile"]
    return len([t for t in times if begin <= t <= end]) / (end - begin)


@step("{output:Output} got {least:d} to {most:d} packets a second meanwhile")
def step_rate(context, output, least, most):
    begin, end = context.world.noted["meanwhile"]
    now = meanwhile(context, [p.time for p in context.world.sent(output)])
    # Both ends of the time can have a packet.
    assert least <= now <= most + 1 / (end - begin), now


@step("{output:Output} got {count:d} packets a second meanwhile")
def step_rate_about(context, output, count):
    begin, end = context.world.noted["meanwhile"]
    now = meanwhile(context, [p.time for p in context.world.sent(output)])
    assert abs(now - count) <= 1.1 / (end - begin), now


@step("the packets of {output:Output} were at least {gap:g} seconds apart")
def step_apart(context, output, gap):
    begin, end = context.world.noted["meanwhile"]
    times = [p.time for p in context.world.sent(output)
             if begin <= p.time <= end]
    gaps = sorted(b - a for a, b in zip(times, times[1:]))
    # Some are late, and the next one is then close behind.
    assert gaps[len(gaps) // 10] >= gap, gaps


@step("{output:Output} gets the last of the new levels")
def step_last_level(context, output):
    context.world.wait_for_levels(output, context.world.noted["last level"])


@step("{output:Output} gets packets with these fields")
def step_fields(context, output):
    """Columns: bytes, field (what it is), value in hexadecimal digits."""
    assert context.world.capture.wait_for(
        lambda: context.world.sent(output), world.WAIT), "it gets nothing"
    data = context.world.sent(output)[-1].data
    for row in context.table:
        first, _, last = row["bytes"].partition(" to ")
        now = data[int(first):int(last or first) + 1]
        assert now == bytes.fromhex(row["value"]), (row["field"], now.hex(" "))


@step("byte {at:d} of the packets of {output:Output} counts from {first:d} to"
      " {last:d} and begins again")
def step_sequence(context, at, output, first, last):
    now = [p.data[at] for p in context.world.sent(output)]
    span = last - first + 1
    assert len(now) > span and now == [
        first + (now[0] - first + i) % span for i in range(len(now))], now


# Universe discovery of sACN


def announced(context):
    """(time, universes) of the lists that the servers sent."""
    lists = []
    for d in context.world.capture.datagrams():
        if ((d.to, d.port) != (world.e131.group(64214), 5568) or d.net != 0 or
                d.source in world.network.NETWORKS.values()):
            continue
        assert d.payload[18:22] == b"\0\0\0\x08" and (
            d.payload[40:44] == b"\0\0\0\x02" and
            d.payload[114:120] == b"\0\0\0\x01\0\0"), d.payload.hex(" ")
        data = d.payload[120:]
        lists.append((d.time, [int.from_bytes(data[i:i + 2], "big")
                               for i in range(0, len(data), 2)]))
    return lists


@step("the server announces the sACN universes {universes:Numbers} {when}"
      " {first:g} to {last:g} seconds later")
def step_announces(context, universes, when, first, last):
    """`when`: "for the first time" or "again"."""
    before = context.world.noted.get("announced", 0)
    assert (when == "again") == (before > 0)
    assert context.world.capture.wait_for(
        lambda: len(announced(context)) > before, last + 2), "it does not"
    at, now = announced(context)[before]
    begin = (announced(context)[before - 1][0] if before else
             context.world.event)
    context.world.noted["announced"] = before + 1
    assert now == universes, now
    assert first <= at - begin <= last, at - begin


@step("the server announces no sACN universes")
def step_announces_none(context):
    assert not announced(context), announced(context)
