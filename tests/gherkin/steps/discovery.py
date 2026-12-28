"""What a client finds over mDNS, and what others announce there."""

from behave import step

import world


@step("the computers have an mDNS service")
def step_mdns(context):
    context.world.start_mdns()


@step("the mDNS service of the server's computer stops")
def step_mdns_stops(context):
    context.world.server.mdns.stop()


@step("the mDNS service of the server's computer starts again")
def step_mdns_starts(context):
    context.world.server.mdns.start()


def find(context, service, name, seconds=20):
    """The instance with this name, on each network that has it."""
    context.world.start()
    seen = []

    def found():
        seen[:] = context.world.mdns.browse(service)
        return [s for s in seen if s.name == name]
    return world.eventually(found, lambda: f"only {seen}", seconds)


@step('a client finds "{name}" as {service:Service} with the port {port:d}')
def step_find(context, name, service, port):
    now = {s.port for s in find(context, service, name)}
    assert now == {port}, now


@step('a client finds "{name}" as {service:Service} with "{key}" being'
      " {value}")
def step_find_txt(context, name, service, key, value):
    """`value`: a text, or the path of a value of the server."""
    if value.startswith('"/'):
        value = str(context.world.server.value(value.strip('"')))
    now = {s.txt.get(key) for s in find(context, service, name)}
    assert now == {value.strip('"')}, now


@step('a client finds "{name}" as {service:Service} only on the network'
      " {net}")
def step_find_net(context, name, service, net):
    number = list(world.network.NETWORKS).index(net)
    now = {s.interface for s in find(context, service, name)}
    assert now == {f"show{number}"}, now


@step('a client no longer finds "{name}" as {service:Service}')
def step_gone(context, name, service):
    world.eventually(
        lambda: name not in [s.name for s in
                             context.world.mdns.browse(service)],
        "it is still there", 20)


@step("another program on the server's computer announces \"{name}\" as"
      " {service:Service}")
def step_taken(context, name, service):
    context.world.servers["A"].mdns.publish(name, service, 9)


@step('another computer announces "{name}" as {service:Service}')
def step_taken_elsewhere(context, name, service):
    context.world.noted[f"withdraw {name}"] = context.world.mdns.publish(
        name, service, 9)


@step('the other computer no longer announces "{name}"')
def step_withdrawn(context, name):
    context.world.noted[f"withdraw {name}"]()


@step("a client finds the server's ID as {service:Service} with the port"
      " {port:d}")
def step_find_id(context, service, port):
    server_id = context.world.server.value("/info/server/id")
    seen = []

    def found():
        seen[:] = context.world.mdns.browse(service)
        # Until the names are settled, it may have the port of another.
        return {s.port for s in seen if s.txt.get("id") == server_id} == {port}
    world.eventually(found, lambda: seen, 20)
