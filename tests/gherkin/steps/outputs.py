"""What the devices behind the servers get."""

import time

import parse
from behave import register_type, step

import world


@parse.with_pattern(world.Levels.PATTERN)
def parse_levels(text):
    return world.Levels(text)


@parse.with_pattern(world.Output.PATTERN)
def parse_output(text):
    return world.Output(text)


register_type(Levels=parse_levels, Output=parse_output)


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
