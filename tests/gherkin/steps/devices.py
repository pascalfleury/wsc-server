"""The lists of devices, and OSCQuery devices and sACN sources for them."""

import json
import uuid

from behave import step

import osc
import world
import wsc


def entry_with(context, path, condition):
    """The first entry of the list that meets the condition, once there is
    one."""
    server = context.world.server
    return world.eventually(
        lambda: next((e for e in server.value(path) if condition(e)), None),
        lambda: f"{path} is {server.value(path)}", 2 * world.WAIT)


def details(entry):
    return entry.get("details", {})


@step('"{path:Path}" has an entry with the name "{name}"')
def step_name(context, path, name):
    entry_with(context, path, lambda e: e.get("name") == name)


# DISCOVER


def listed(context, name):
    status, kind, data = wsc.answer_of(context.world.client(name).next_fresh())
    assert kind == 1, kind
    return status, json.loads(data)


@step('client {name:w} gets STATE_ANSWER({status:w}) with the list of'
      ' "{path:Path}"')
def step_same(context, name, status, path):
    now = listed(context, name)
    assert now[0] == status and now[1] == context.world.server.value(path), now


@step("client {name:w} gets STATE_ANSWER({status:w}) with {count:d} entries")
def step_count(context, name, status, count):
    now = listed(context, name)
    assert now[0] == status and len(now[1]) == count, now


@step("client {name:w} gets STATE_ANSWER({status:w}) with {count:d} entries,"
      " of which {brief:d} have no details")
def step_brief(context, name, status, count, brief):
    now = listed(context, name)
    assert now[0] == status and len(now[1]) == count, now
    assert len([e for e in now[1] if "details" not in e]) == brief, now


# sACN sources


def announce(context, cid, universes, **page):
    context.world.start()
    source = context.world.console(cid)
    source.cid = uuid.UUID(cid)
    source.announce(universes, **page)


@step("an sACN source with the ID {cid} announces the universes"
      " {universes:Numbers}")
def step_announces(context, cid, universes):
    announce(context, cid, universes)


@step("an sACN source with the ID {cid} announces page {page:d} of {pages:d}"
      " with the universes {first:d} to {last:d}")
def step_announces_page(context, cid, page, pages, first, last):
    announce(context, cid, range(first, last + 1), page=page - 1,
             last=pages - 1)


@step("an sACN source with the ID {cid} announces the universes {first:d} to"
      " {last:d} on {pages:d} pages")
def step_announces_pages(context, cid, first, last, pages):
    size = (last - first + 1) // pages
    for page in range(pages):
        begin = first + page * size
        announce(context, cid, range(begin, begin + size), page=page,
                 last=pages - 1)


@step('"{path:Path}" has an entry with {count:d} universes')
def step_universes(context, path, count):
    entry_with(context, path, lambda e: len(details(e)["universes"]) == count
               and "more_universes" not in details(e))


@step('"{path:Path}" has an entry with {count:d} universes and'
      ' "more_universes"')
def step_more_universes(context, path, count):
    entry_with(context, path, lambda e: len(details(e)["universes"]) == count
               and details(e).get("more_universes") is True)


# OSCQuery


def methods(count, size):
    """Methods that take about `size` bytes each as the server lists them."""
    return [{"FULL_PATH": f"/{i:05}", "TYPE": "f",
             "DESCRIPTION": "x" * (size - 45)} for i in range(count)]


def start_device(context, name, has):
    device = osc.QueryDevice(has)
    context.world.on_end(device.close)
    context.world.mdns.publish(name, "_oscjson._tcp", device.port)
    context.world.noted["device"] = device


@step('an OSCQuery device "{name}" with {count:d} methods of {size:d} bytes')
def step_device(context, name, count, size):
    start_device(context, name, methods(count, size))


@step('an OSCQuery device "{name}" has the method {method:Json}')
def step_device_method(context, name, method):
    start_device(context, name, [method])


@step("the OSCQuery device has {count:d} methods of {size:d} bytes")
def step_device_changes(context, count, size):
    context.world.noted["device"].methods = methods(count, size)


@step("the OSCQuery device no longer answers")
def step_device_silent(context):
    context.world.noted["device"].answers = False


@step("the OSCQuery device was asked each {interval:g} seconds")
def step_device_asked(context, interval):
    requests = context.world.noted["device"].requests
    world.eventually(lambda: len(requests) >= 3, "not asked", 3 * interval)
    gaps = [b - a for a, b in zip(requests[-3:], requests[-2:])]
    assert all(abs(g - interval) < 0.5 for g in gaps), gaps


@step("the server knows the methods of {count:d} OSCQuery devices")
def step_known(context, count):
    server = context.world.server
    world.eventually(
        lambda: len([e for e in server.value("/info/osc/devices")
                     if "methods" in details(e)]) == count,
        lambda: server.value("/info/osc/devices"), 2 * world.WAIT)


@step('the entry "{name}" of "{path:Path}" has the details {wanted:Json}')
def step_details(context, name, path, wanted):
    entry_with(context, path,
               lambda e: e["name"] == name and details(e) == wanted)


@step('the entry "{name}" of "{path:Path}" has no details')
def step_no_details(context, name, path):
    entry_with(context, path,
               lambda e: e["name"] == name and "details" not in e)


@step('the entry "{name}" of "{path:Path}" has {count:d} methods')
def step_methods(context, name, path, count):
    entry_with(context, path, lambda e: e["name"] == name and
               len(details(e).get("methods", [])) == count)


@step('the entry "{name}" of "{path:Path}" has {least:d} to {most:d} methods,'
      ' and counts the rest up to {total:d} in "methods_left_out"')
def step_methods_left_out(context, name, path, least, most, total):
    now = details(entry_with(context, path, lambda e: e["name"] == name and
                             "methods_left_out" in details(e)))
    count = len(now["methods"])
    assert least <= count <= most and (
        count + now["methods_left_out"] == total), (count,
                                                    now["methods_left_out"])
