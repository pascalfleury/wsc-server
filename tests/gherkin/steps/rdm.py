"""An Art-Net gateway with RDM devices."""

import time

from behave import step

import artnet
import packets
import world
import wsc

PORT_ADDRESS = 5


def start(context, devices, listed=True, **node):
    """`devices`: the UIDs at each Port-Address."""
    context.world.set("/outputs/rdm/enabled", True)
    context.world.start()
    context.world.node = artnet.Node(
        list(devices), {port: [artnet.Device(uid) for uid in uids]
                        for port, uids in devices.items()})
    for name, value in node.items():
        setattr(context.world.node, name, value)
    context.world.on_end(context.world.node.close)
    if listed:
        count = sum(len(uids) for uids in devices.values())
        world.eventually(
            lambda: len(context.world.server.value("/info/rdm/devices")) ==
            count, "the devices are not listed")


def devices_of(context):
    return [d for port in context.world.node.devices.values() for d in port]


def device_of(context, uid=None):
    """The device with this UID, or else the only one."""
    return next(d for d in devices_of(context)
                if uid is None or d.uid == artnet.uid(uid))


@step("an Art-Net gateway with the RDM device {uid:Uid}")
def step_gateway(context, uid):
    start(context, {PORT_ADDRESS: [uid]})


@step("an Art-Net gateway with the RDM devices {uid:Uid} and {other:Uid}")
def step_gateway_two(context, uid, other):
    start(context, {PORT_ADDRESS: [uid, other]})


@step("an Art-Net gateway with the RDM device {uid:Uid} that sends no tables")
def step_gateway_mute(context, uid):
    start(context, {PORT_ADDRESS: [uid]}, listed=False, sends_tables=False)
    world.eventually(lambda: context.world.node.table_requests,
                     "nobody asks for the table")


@step("an Art-Net gateway at the Port-Addresses {one:d} and {two:d} with one"
      " RDM device each")
def step_gateway_ports(context, one, two):
    start(context, {one: ["6574:00000001"], two: ["6574:00000002"]},
          listed=False)


@step("the gateway gets the RDM device {uid:Uid}")
def step_gets_device(context, uid):
    node = context.world.node
    node.devices[PORT_ADDRESS].append(artnet.Device(uid))
    node.send_table(context.world.server.address, PORT_ADDRESS)


@step("the gateway loses the RDM device {uid:Uid}")
def step_loses_device(context, uid):
    node = context.world.node
    node.devices[PORT_ADDRESS].remove(device_of(context, uid))
    node.send_table(context.world.server.address, PORT_ADDRESS)


@step("the gateway sends its table")
def step_sends_table(context):
    context.world.node.send_table(context.world.server.address, PORT_ADDRESS)


@step("the gateway sends no tables any more")
def step_no_tables(context):
    context.world.node.sends_tables = False


@step("the gateway is asked for the table of Port-Address {port:d} every"
      " {interval:g} seconds")
def step_tables(context, port, interval):
    asked = context.world.node.table_requests
    world.eventually(lambda: len(asked) >= 3, "not asked", 3 * interval)
    assert {p for _, p in asked} == {port}, asked
    gaps = [b[0] - a[0] for a, b in zip(asked, asked[1:])]
    assert all(abs(g - interval) < 0.3 for g in gaps), gaps


@step("the gateway is asked for no table of Port-Address {port:d}")
def step_no_table_of(context, port):
    time.sleep(world.QUIET)
    asked = [p for _, p in context.world.node.table_requests]
    assert asked and port not in asked, asked


@step("the node is asked for no table")
def step_no_table(context):
    assert not context.world.node.table_requests


@step("the gateway never had two requests at a time")
def step_one_at_a_time(context):
    busy = sorted(context.world.node.busy)
    assert all(end <= begin for (_, end), (begin, _) in zip(busy, busy[1:])), (
        busy)


# What the device does


@step("the parameter {pid:Hex} of the device is {data:Bytes}")
def step_parameter(context, pid, data):
    device_of(context).parameters[pid] = data


@step("the device answers next with {kind:RdmType} {data:Bytes}")
def step_script(context, kind, data):
    device_of(context).script.append((kind, data))


@step("the device {uid:Uid} answers next with {kind:RdmType} {data:Bytes}")
def step_script_of(context, uid, kind, data):
    device_of(context, uid).script.append((kind, data))


@step("the device answers {count:d} times with {kind:RdmType} and {size:d}"
      " bytes")
def step_script_many(context, count, kind, size):
    device_of(context).script += [(kind, bytes(size))] * count


@step("the device then has {data:Bytes} for GET {pid:Hex} in its queue")
def step_queue(context, data, pid):
    device_of(context).queue.append((False, pid, data))


@step("the device puts the answer to SET {pid:Hex} in its queue")
def step_queue_set(context, pid):
    device_of(context).queue.append((True, pid, b""))


@step("messages about {count:d} parameters are in the queue of the device")
def step_queue_many(context, count):
    device_of(context).queue[:] = [(False, 0x8000 + i, b"\1")
                                   for i in range(count)]


@step("the device has no queue")
def step_no_queue(context):
    device_of(context).has_queue = False


@step("the device is silent")
def step_silent(context):
    device_of(context).is_silent = True


@step("the device needs {seconds:g} seconds for each answer")
@step("each device needs {seconds:g} seconds for each answer")
def step_delay(context, seconds):
    for device in devices_of(context):
        device.delay = seconds


@step("the device puts every answer off for {seconds:g} seconds")
def step_puts_off(context, seconds):
    device_of(context).puts_off = int(seconds * 10).to_bytes(2, "big")


# What the device got


@step("the device got these requests")
def step_requests(context):
    """Columns: request, such as "GET 0060", and bytes."""
    now = [(f"{'SET' if r.set else 'GET'} {r.pid:04X}", r.data)
           for r in device_of(context).requests]
    assert now == [(row["request"], bytes.fromhex(row["bytes"]))
                   for row in context.table], now


@step("the device got {count:d} requests")
def step_request_count(context, count):
    now = device_of(context).requests
    assert len(now) == count, now


@step("the device got {count:d} requests, {least:g} to {most:g} seconds apart")
def step_request_gaps(context, count, least, most):
    times = [r.time for r in device_of(context).requests]
    gaps = [b - a for a, b in zip(times, times[1:])]
    assert len(times) == count and all(least <= g <= most for g in gaps), gaps


@step("the device was asked with the sub-device {number:d}")
def step_sub_device(context, number):
    now = device_of(context).requests
    assert [r.sub for r in now] == [number], now


@step("the queue of the device {uid:Uid} was asked every {least:g} to {most:g}"
      " seconds")
def step_queue_gaps(context, uid, least, most):
    times = device_of(context, uid).queue_requests
    gaps = [b - a for a, b in zip(times, times[1:])]
    assert gaps and all(least <= g <= most for g in gaps), gaps


@step("the queue of the device {uid:Uid} was asked once")
def step_queue_once(context, uid):
    assert len(device_of(context, uid).queue_requests) == 1, (
        device_of(context, uid).queue_requests)


# The client


@step("client {name:w} sends STATE_QUERY(RDM_SET {target}) with {count:d}"
      " extra bytes")
def step_send_large(context, name, target, count):
    client = context.world.client(name)
    client.mark()
    packet = packets.Packet(f"STATE_QUERY(RDM_SET {target} {'00' * count})"
                            " for RDM over UDP")
    client.send_raw(packet.encode(client.next_id()))


def answer(context, name, seconds=world.WAIT):
    return wsc.answer_of(context.world.client(name).next_fresh(seconds))


@step("client {name:w} gets STATE_ANSWER({status:w}) with the bytes"
      " {data:Bytes}")
def step_answer_bytes(context, name, status, data):
    now = answer(context, name)
    assert now == (status, 0, data), now


@step("client {name:w} gets STATE_ANSWER({status:w}) with {count:d} bytes")
def step_answer_size(context, name, status, count):
    now = answer(context, name)
    assert (now[0], len(now[2])) == (status, count), (now[0], len(now[2]))


@step("client {name:w} gets STATE_ANSWER({status:w}) {first:g} to {last:g}"
      " seconds later")
def step_answer_later(context, name, status, first, last):
    now = answer(context, name, last + 2)
    after = time.monotonic() - context.world.event
    assert now[0] == status and first <= after <= last, (now, after)


@step("client {name:w} gets {count:d} times STATE_ANSWER({status:w}), in the"
      " order of the queries")
def step_answers(context, name, count, status):
    client = context.world.client(name)
    ids = []
    for _ in range(count):
        packet = client.next_fresh()
        assert wsc.answer_of(packet)[0] == status, packet
        ids.append(int.from_bytes(packet.payload[:4], "big"))
    assert ids == sorted(ids), ids


@step("client {name:w} gets the values of {count:d} parameters within"
      " {seconds:g} seconds")
def step_values(context, name, count, seconds):
    client = context.world.client(name)
    with client.changed:
        assert client.changed.wait_for(client.feedback, world.WAIT), "none"
        assert client.changed.wait_for(
            lambda: len({f["parameter"] for f in client.feedback()}) == count,
            seconds), client.feedback()
