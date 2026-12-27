"""sACN consoles that send to the server."""

import socket
import time

from behave import step

import e131
import network
import world

IGNORED = {
    # The packet of a step: what it has instead of a good one.
    "with the option Preview_Data": {"options": e131.PREVIEW},
    "with the START code 0xDD": {"start_code": 0xDD},
    "that lost its last byte": {"damage": True},
    "with the priority 201": {"priority": 201},
    "with the sequence of the last one": {"behind": 0},
    "whose sequence is 19 behind the last one": {"behind": 19},
}


@step("source {name:w} sends universe {universe:d} with {levels:Levels}")
def step_send(context, name, universe, levels):
    context.world.console(name).send(universe, levels.packet())


@step("source {name:w} sends universe {universe:d} with {levels:Levels}"
      " and the priority {priority:d}")
def step_send_priority(context, name, universe, levels, priority):
    context.world.console(name).send(
        universe, levels.packet(), priority=priority)


@step("source {name:w} sends universe {universe:d} with {levels:Levels}"
      " by multicast on the network {net}")
def step_send_on(context, name, universe, levels, net):
    context.world.console(name).send(
        universe, levels.packet(), via=network.NETWORKS[net])


@step("source {name:w} sends universe {universe:d} with {levels:Levels}"
      " to the server's address")
def step_send_unicast(context, name, universe, levels):
    context.world.console(name).send(
        universe, levels.packet(), to=context.world.server.address)


@step("source {name:w} sends universe {universe:d} with {levels:Levels}"
      " and the synchronisation address {sync:d}")
def step_send_sync(context, name, universe, levels, sync):
    context.world.console(name).send(universe, levels.packet(), sync=sync)


@step("source {name:w} sends universe {universe:d} with {levels:Levels},"
      " the synchronisation address {sync:d} and Force_Synchronization {force}")
def step_send_force(context, name, universe, levels, sync, force):
    context.world.console(name).send(
        universe, levels.packet(), sync=sync,
        options={"on": e131.FORCE_SYNC, "off": 0}[force])


@step("source {name:w} sends a synchronisation packet for {address:d}")
def step_sync(context, name, address):
    context.world.console(name).send_sync(address)


@step("no synchronisation packet comes for {seconds:g} seconds")
def step_no_sync(context, seconds):
    time.sleep(seconds)


@step("source {name:w} sends one packet {what} for universe {universe:d}"
      " with {levels:Levels}")
def step_one_packet(context, name, what, universe, levels):
    context.world.console(name).send_once(
        universe, levels.packet(), **IGNORED[what])


@step("a packet for universe {universe:d} with {levels:Levels} arrives that has"
      " the CID of {output:Output}")
def step_own_packet(context, universe, levels, output):
    cid = context.world.sent(output)[-1].cid
    context.world.console("thief").send_once(
        universe, levels.packet(), cid=cid)


@step("source {name:w} goes on with a sequence that is {behind:d} behind and"
      " {levels:Levels} for universe {universe:d}")
def step_sequence(context, name, behind, levels, universe):
    context.world.console(name).send_once(
        universe, levels.packet(), behind=behind, keep=True)


@step("source {name:w} falls silent")
def step_silent(context, name):
    console = context.world.console(name)
    console.fall_silent()
    context.world.event = console.last_sent


@step("source {name:w} ends its streams with Stream_Terminated"
      " and {levels:Levels}")
def step_terminate(context, name, levels):
    console = context.world.console(name)
    console.terminate(levels.packet())
    context.world.event = console.last_sent


@step("the server sends nothing back to source {name:w}")
def step_nothing_back(context, name):
    time.sleep(world.QUIET)
    port = context.world.console(name).port
    back = [d for d in context.world.capture.datagrams()
            if d.to == network.HERE and d.port == port]
    assert not back, back


@step("another program has UDP port {port:d} of the server's computer")
def step_port_taken(context, port):
    with context.world.hosts["A"].inside():
        taken = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    context.world.on_end(taken.close)
    taken.bind(("0.0.0.0", port))
