"""Settings, and the JSON API that changes them."""

import json
import time

import parse
from behave import register_type, step

import world


@parse.with_pattern(r'\[.*\]|\{.*\}|"[^"]*"|-?\d+(?:\.\d+)?|true|false|null')
def parse_json(text):
    return json.loads(text)


register_type(Json=parse_json)


def patch(context, path, value):
    context.world.answer = context.world.server.request(
        "PATCH", "/cfg", world.nested(path, value))


@step('the setting "{path}" is {value:Json}')
def step_setting(context, path, value):
    context.world.set(path, value)


@step('server {name:w} has the setting "{path}" with the value {value:Json}')
def step_setting_of(context, name, path, value):
    context.world.set(path, value, name)


@step('a client sets "{path}" to {value:Json}')
def step_change(context, path, value):
    patch(context, path, value)


@step('a client sets "{path}" to a list of {count:d} times {value:Json}')
def step_change_list(context, path, count, value):
    patch(context, path, [value] * count)


@step("the change is accepted")
def step_accepted(context):
    assert context.world.answer.status == 200, context.world.answer


@step("the change is refused with the code {code:w}")
def step_refused(context, code):
    status, body = context.world.answer
    assert 400 <= status < 500, context.world.answer
    codes = [detail["code"] for detail in body["error"]["details"]]
    assert codes == [code], body


@step("a client restarts the server")
def step_restart(context):
    server = context.world.server
    answer = server.request("POST", "/restart")
    assert answer.status == 202, answer
    deadline = time.monotonic() + world.WAIT
    while server.get("/info/server/generation") < answer.body["generation"]:
        assert time.monotonic() < deadline, "the server does not restart"
        time.sleep(0.05)


@step('"/info/server/last_restart" has an error with "{text}"')
def step_failed_start(context, text):
    last = context.world.server.get("/info/server/last_restart")
    assert last and text in last["error"], last


@step('the server runs with the old value of "{path}"')
def step_old_value(context, path):
    pending = context.world.server.get("/info/config/pending_restart")
    assert path in json.dumps(pending), pending
