"""Art-Net nodes and controllers beside the server."""

import time

from behave import step

import artnet
import world


def start(context, *args, **kwargs):
    node = artnet.Node(*args, **kwargs)
    context.world.node = node
    context.world.on_end(node.close)
    return node


@step("an Art-Net node that plays the Port-Addresses {ports:Numbers}")
@step("an Art-Net node starts that plays the Port-Addresses {ports:Numbers}")
def step_node(context, ports):
    start(context, ports)


@step("{count:d} Art-Net nodes with one address")
def step_nodes(context, count):
    start(context, [5]).others = count - 1


@step('the node changes its name to "{name}"')
def step_name(context, name):
    context.world.node.long_name = name


@step("the node has no long name")
def step_no_name(context):
    context.world.node.long_name = ""


@step("the node falls silent")
def step_silent(context):
    context.world.node.answers = False
    context.world.event = time.monotonic()


@step("the node gets an ArtPoll every {interval:g} seconds")
def step_polls(context, interval):
    context.world.start()
    polls = context.world.node.polls
    begin = len(polls)
    world.eventually(lambda: len(polls) >= begin + 4,
                     lambda: f"only {len(polls) - begin}")
    gaps = [b - a for a, b in zip(polls[begin + 1:], polls[begin + 2:])]
    assert all(abs(g - interval) < 0.2 for g in gaps), gaps


@step("the node gets an ArtPoll {first:g} to {last:g} seconds later")
def step_poll_later(context, first, last):
    event = context.world.event
    polls = context.world.node.polls
    at = world.eventually(lambda: [t for t in polls if t >= event],
                          "no ArtPoll")[0]
    assert first <= at - event <= last, at - event


@step("the node gets no ArtPoll for {seconds:g} seconds")
def step_no_poll(context, seconds):
    context.world.start()
    time.sleep(0.2)  # what the step before caused
    count = len(context.world.node.polls)
    time.sleep(seconds)
    assert len(context.world.node.polls) == count


@step("an Art-Net controller")
def step_controller(context):
    start(context).answers = False


@step("the controller sends an ArtPoll")
def step_sends_poll(context):
    server = context.world.server
    context.world.event = time.monotonic()
    context.world.node.poll(server.address)


@step("the controller sends an ArtPoll for a range of Port-Addresses")
def step_sends_targeted(context):
    server = context.world.server
    context.world.event = time.monotonic()
    context.world.node.poll(server.address, flags=0x20)


@step("the controller sends the bytes {data:Bytes}")
def step_sends_bytes(context, data):
    server = context.world.server
    context.world.event = time.monotonic()
    context.world.node.send_raw(server.address, data)


@step("the controller gets an ArtPollReply {first:g} to {last:g} seconds"
      " later")
def step_reply(context, first, last):
    event = context.world.event
    replies = context.world.node.poll_replies
    at, reply = world.eventually(
        lambda: [r for r in replies if r[0] >= event], "no ArtPollReply")[0]
    assert first <= at - event <= last, at - event
    context.world.noted["reply"] = reply


@step("the controller gets no ArtPollReply for {seconds:g} seconds")
def step_no_reply(context, seconds):
    event = context.world.event
    time.sleep(seconds)
    assert not [r for r in context.world.node.poll_replies if r[0] >= event]


@step("the ArtPollReply has the address {ip}, the style {style:d}, {ports:d}"
      " ports, the OEM code {oem} and the ESTA code {esta}")
def step_reply_fields(context, ip, style, ports, oem, esta):
    reply = context.world.noted["reply"]
    assert (reply.ip, reply.style, reply.ports, reply.oem, reply.esta) == (
        ip, style, ports, int(oem, 0), int(esta, 0)), reply


def number_of(report, form):
    """The digits of `report` in the place of NNNN."""
    before, after = form.split("NNNN")
    number = report[len(before):-len(after)]
    assert report == before + number + after and len(number) == 4, report
    return int(number)


@step('the ArtPollReply has the report "{form}"')
def step_reply_report(context, form):
    context.world.noted["report"] = number_of(
        context.world.noted["reply"].report, form)


@step('the ArtPollReply has the report "{form}" with a higher number')
def step_reply_report_next(context, form):
    now = number_of(context.world.noted["reply"].report, form)
    assert now > context.world.noted["report"], now
