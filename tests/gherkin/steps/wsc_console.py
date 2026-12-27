"""WSC clients that send to the server, and the next hop that gets from it."""

import struct
import time

from behave import step

import network
import world
import wsc


@step("a WSC client sends {output:Output} with {levels:Levels}"
      " and the priority {priority:d}")
def step_send(context, output, levels, priority):
    context.world.wsc_client().send_channels(
        wsc.SACN if output.sacn else wsc.ART_NET, output.universe,
        levels.packet(), priority, output.unicast)


@step("the server passes Art-Net on to a next hop")
def step_next_hop(context):
    hop = wsc.NextHop(network.HERE)
    context.world.next_hop = hop
    context.world.on_end(hop.close)
    context.world.set("/outputs/artnet/enabled", False)
    context.world.set("/outputs/wsc/next", hop.url)


@step("the next hop gets STREAM_CHANNELS for Art-Net Port-Address {universe:d}"
      " with {levels:Levels} from channel 1 and the parameter"
      " PRIORITY {priority:d}")
def step_hop_gets(context, universe, levels, priority):
    hop = context.world.next_hop
    with hop.changed:
        assert hop.changed.wait_for(lambda: hop.packets, world.WAIT), (
            "the next hop got nothing")
        packet = hop.packets[-1]
    assert packet.type == "STREAM_CHANNELS", packet
    assert struct.unpack_from("!HHH", packet.payload) == (universe, 1, 512)
    assert levels.match(packet.payload[6:]), packet
    assert packet.transport[:2] == bytes([wsc.ART_NET, wsc.UDP]), packet
    assert packet.transport.endswith(
        bytes([1, wsc.PRIORITY, 1, priority])), packet


@step("the next hop gets only STREAM_CHANNELS")
def step_hop_gets_only(context):
    hop = context.world.next_hop
    with hop.changed:
        assert hop.changed.wait_for(lambda: hop.packets, world.WAIT), (
            "the next hop got nothing")
    time.sleep(world.QUIET)
    assert {p.type for p in hop.packets} == {"STREAM_CHANNELS"}, hop.packets
