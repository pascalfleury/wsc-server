"""The server's program, its log and the computer that it runs on."""

import re
import socket
import threading
import time

from behave import step

import world


@step("the server runs")
def step_runs(context):
    context.world.start()
    assert context.world.server.get("/info/server/generation") >= 1


@step("the server program is stopped")
def step_stop(context):
    context.world.server.stop()


@step("the server program starts again")
def step_start_again(context):
    server = context.world.server
    server.stop()
    server.start()
    context.world.event = time.monotonic()


@step('the server program ends at once with an error that says "{text}"')
def step_does_not_start(context, text):
    output = context.world.configure().fail_to_start()
    assert text in output, output


@step('the log says "{text}"')
def step_log(context, text):
    server = context.world.server
    world.eventually(lambda: text in server.log(), server.log)


@step('the log does not say "{text}"')
def step_not_log(context, text):
    time.sleep(world.QUIET)
    assert text not in context.world.server.log(), context.world.server.log()


@step('the log says "{text}" {count:d} times')
def step_log_times(context, text, count):
    now = context.world.server.log().count(text)
    assert now == count, f"{now} times:\n{context.world.server.log()}"


def take(context, kind, port, patient=False):
    """A socket on the server's computer that has the port."""
    udp = {"UDP": True, "TCP": False}[kind]
    with context.world.servers["A"].host.inside():
        taken = socket.socket(
            socket.AF_INET, socket.SOCK_DGRAM if udp else socket.SOCK_STREAM)
    context.world.on_end(taken.close)
    context.world.noted[f"port {port}"] = taken
    if not udp:
        taken.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    while True:
        try:
            taken.bind(("0.0.0.0", port))
            break
        except OSError:
            if not patient:
                raise
            time.sleep(0.0005)
    if not udp:
        taken.listen()


@step("another program has {kind:w} port {port:d} of the server's computer")
def step_port_taken(context, kind, port):
    take(context, kind, port)


@step("another program takes TCP port {port:d} as soon as the server leaves"
      " it")
def step_port_waits(context, port):
    threading.Thread(target=take, args=(context, "TCP", port, True),
                     daemon=True).start()


@step("the other program leaves port {port:d}")
def step_port_free(context, port):
    context.world.noted[f"port {port}"].close()


@step("the server program is started")
def step_started(context):
    context.world.start(wait=False)
    context.world.event = time.monotonic()


@step("the server program stops within {seconds:d} seconds when it is asked"
      " to")
def step_stops(context, seconds):
    begin = time.monotonic()
    context.world.server.stop()
    assert time.monotonic() - begin < seconds, time.monotonic() - begin


@step('the log says "{text}" at least {count:d} times within {seconds:d}'
      ' seconds')
def step_log_often(context, text, count, seconds):
    server = context.world.server
    world.eventually(lambda: server.log().count(text) >= count, server.log,
                     seconds)


@step("port {port:d} of {address} accepts connections {first:d} to {last:d}"
      " seconds later")
def step_port_later(context, port, address, first, last):
    def accepts():
        try:
            socket.create_connection((address, port), 1).close()
            return True
        except OSError:
            return False
    world.eventually(accepts, "it accepts nothing", last)
    after = time.monotonic() - context.world.event
    assert first <= after <= last, f"after {after:.1f} seconds"


@step("port {port:d} of {address} accepts {what:w} from {where}")
def step_port(context, port, address, what, where):
    server = context.world.server

    def accepts():
        try:
            socket.create_connection((address, port), 1).close()
            return True
        except OSError:
            return False

    def check():
        if where == "the server's computer":
            with server.host.inside():
                return accepts()
        assert where == "another computer", where
        return accepts()
    wanted = {"connections": True, "nothing": False}[what]
    world.eventually(lambda: check() is wanted, f"it does not accept {what}")


# Network adapters


@step("the adapter {net:Adapter} is unplugged")
@step("the adapter {net:Adapter} of the server's computer is missing")
def step_unplug(context, net):
    context.world.servers["A"].host.unplug(net)
    context.world.event = time.monotonic()


@step("the adapter {net:Adapter} is plugged in")
def step_plug_in(context, net):
    context.world.servers["A"].host.plug_in(net)
    context.world.event = time.monotonic()


@step("the adapter {net:Adapter} gets the address {address}")
def step_address(context, net, address):
    with context.world.servers["A"].host.inside():
        world.network.ip(f"address flush dev net{net}")
        world.network.ip(f"address add {address} brd + dev net{net}")
    context.world.event = time.monotonic()


@step('within {seconds:d} seconds "/info/interfaces" lists {names}')
def step_interfaces(context, seconds, names):
    """`names`: such as "net0 as used, net1 without an address"."""
    wanted = {}
    for name, how in re.findall(r"(\w+) (as used|as unused|without an address)",
                                names):
        wanted[name] = how

    def listed():
        return {i["name"]: ("without an address" if not i.get("address") else
                            "as used" if i["used"] else "as unused")
                for i in context.world.server.get("/info/interfaces")}
    left = context.world.event + seconds - time.monotonic()
    world.eventually(lambda: listed() == wanted, lambda: str(listed()), left)
