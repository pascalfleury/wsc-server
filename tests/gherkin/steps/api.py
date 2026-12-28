"""The JSON API: settings, state, info and the stream of changes."""

import datetime
import gzip
import http.client
import json
import re
import socket
import threading
import time
import urllib.error
import urllib.request
import uuid

from behave import step

import world

SERVER_ID = "X-WSC-Server-Id"


def send(context, method, path, **more):
    assert path.startswith("/api/v1"), path
    server = context.world.server
    context.world.event = time.monotonic()
    context.world.answer = server.request(
        method, path.removeprefix("/api/v1"), **more)


def pick(value, pointer):
    """The part of a JSON value at a JSON Pointer."""
    for key in pointer.split("/")[1:]:
        key = key.replace("~1", "/").replace("~0", "~")
        value = value[int(key) if isinstance(value, list) else key]
    return value


# Settings before the start, and the file that keeps them


@step('the setting "{path:Path}" is {value:Json}')
def step_setting(context, path, value):
    context.world.set(path, value)


@step('server {name:w} has the setting "{path:Path}"'
      ' with the value {value:Json}')
def step_setting_of(context, name, path, value):
    context.world.set(path, value, name)


@step('the command line has "{flag}"')
def step_flag(context, flag):
    context.world.configure().flags.append(flag)


@step('the file "{name}" in the state directory contains {text}')
def step_file(context, name, text):
    (context.world.servers["A"].state / name).write_text(text)


@step('the file "{name}" in the state directory has the text {text:Json}')
def step_file_json(context, name, text):
    step_file(context, name, text)


@step('the file "{name}" still has the text {text:Json}')
def step_file_still(context, name, text):
    assert (context.world.servers["A"].state / name).read_text() == text


@step("the state directory is emptied")
def step_wipe(context):
    for file in context.world.servers["A"].state.iterdir():
        file.unlink()


@step('the file "{name}" is "{path:Path}" and a line break')
def step_file_is(context, name, path):
    server = context.world.server
    assert (server.state / name).read_text() == server.value(path) + "\n"


@step('"{path:Path}" is a UUID of version 4')
def step_uuid(context, path):
    text = context.world.server.value(path)
    assert str(uuid.UUID(text)) == text and uuid.UUID(text).version == 4, text


@step('the file "{name}" has "{pointer:Path}" with the value {value:Json}')
def step_file_value(context, name, pointer, value):
    file = context.world.servers["A"].state / name

    def written():
        try:
            return pick(json.loads(file.read_text()), pointer) == value
        except (OSError, KeyError, IndexError):
            return False
    world.eventually(written, lambda: file.read_text())


@step('the file "{name}" soon has "{pointer:Path}" with the value {value:Json}')
def step_file_soon(context, name, pointer, value):
    file = context.world.servers["A"].state / name
    world.eventually(
        lambda: file.exists() and
        pick(json.loads(file.read_text()), pointer) == value,
        lambda: file.read_text() if file.exists() else "no such file", 15)


@step('there is no file "{name}" in the state directory')
def step_no_file(context, name):
    assert not (context.world.servers["A"].state / name).exists()


@step("nothing can be written to the state directory")
def step_disk_full(context):
    server = context.world.server
    # The program runs as root of its namespace, which passes file modes.
    pid, state = server.process.process.pid, str(server.state)
    world.network.run_in_mounts(pid, ["mount", "--bind", state, state])
    world.network.run_in_mounts(
        pid, ["mount", "-o", "remount,bind,ro", state])


@step("the state directory can be written to again")
def step_disk_free(context):
    server = context.world.server
    world.network.run_in_mounts(
        server.process.process.pid, ["umount", str(server.state)])


# Reading and changing values


@step('a client sets "{path:Path}" to {value:Json}')
def step_change(context, path, value):
    send(context, "PATCH", "/api/v1/cfg", body=world.nested(path, value))


@step('a client sets "{path:Path}" to a list of {count:d} times {value:Json}')
def step_change_list(context, path, count, value):
    step_change(context, path, [value] * count)


@step('a client sets "{path:Path}" to one less than {value:d}')
def step_change_less(context, path, value):
    step_change(context, path, value - 1)


@step('a client sets "{path:Path}" to one more than {value:d}')
def step_change_more(context, path, value):
    step_change(context, path, value + 1)


@step('a client sets "{path:Path}" to a table of {count:d} keys'
      ' with {value:Json}')
def step_change_table(context, path, count, value):
    step_change(context, path, {f"key{i}": value for i in range(count)})


@step('a client sets "{path:Path}" to a text of {count:d} characters')
def step_change_text(context, path, count):
    step_change(context, path, "a" * count)


@step('a client removes the entry "{path:Path}" of the state')
def step_remove_state(context, path):
    send(context, "PATCH", "/api/v1/state", body=world.nested(path, None))


@step("the change is accepted")
def step_accepted(context):
    assert context.world.answer.status == 200, context.world.answer


@step("the change is refused with the code {code:w}")
def step_refused(context, code):
    status, body, _ = context.world.answer
    assert 400 <= status < 500, context.world.answer
    codes = [detail["code"] for detail in body["error"]["details"]]
    assert codes == [code], body


@step('"{path:Path}" is {value:Json}')
def step_value(context, path, value):
    server = context.world.server
    world.eventually(lambda: server.value(path) == value,
                     lambda: f"it is {server.value(path)}")


@step('"{path:Path}" is at least {least:d}')
def step_at_least(context, path, least):
    server = context.world.server
    world.eventually(lambda: server.value(path) >= least,
                     lambda: f"{path} is {server.value(path)}")


@step('"{path:Path}" has {count:d} entries')
def step_entries(context, path, count):
    server = context.world.server
    world.eventually(lambda: len(server.value(path)) == count,
                     lambda: f"{path} is {server.value(path)}")


@step('"{path:Path}" has the keys {keys:Json}')
def step_keys(context, path, keys):
    server = context.world.server
    world.eventually(lambda: sorted(server.value(path)) == sorted(keys),
                     lambda: f"{path} is {server.value(path)}")


@step('"{path:Path}" is still {value:Json}')
def step_value_still(context, path, value):
    time.sleep(world.QUIET)
    now = context.world.server.value(path)
    assert now == value, now


@step('the {layer:w} layer has "{path:Path}" with the value {value:Json}')
def step_layer(context, layer, path, value):
    now = context.world.server.get(f"/cfg{path}?layer={layer}")
    assert now == value, now


@step('"{path:Path}" waits for a restart, "{api}" being {value:Json}')
def step_pending_api(context, path, api, value):
    assert api == "api"
    pending = {entry["path"]: entry for entry in
               context.world.server.get("/info/config/pending_restart")}
    assert path in pending and pending[path]["api"] is value, pending


@step('"{path:Path}" does not wait for a restart')
def step_not_pending(context, path):
    pending = context.world.server.get("/info/config/pending_restart")
    assert path not in json.dumps(pending), pending


@step('the server runs with the old value of "{path:Path}"')
def step_old_value(context, path):
    pending = context.world.server.get("/info/config/pending_restart")
    assert path in json.dumps(pending), pending


# The schema


@step('the schema of "{path:Path}" has "{key:Path}" with the value'
      ' {value:Json}')
def step_schema(context, path, key, value):
    schema = context.world.server.get(f"/schema/cfg{path}")
    assert pick(schema, key) == value, schema


@step("every value of the settings has a largest size in the schema")
def step_all_bounded(context):
    def check(schema, path):
        if "enum" in schema or schema.get("type") == "boolean":
            return
        kinds = schema.get("type", "object")
        for kind in [kinds] if isinstance(kinds, str) else kinds:
            for bound in {"string": ["maxLength"], "array": ["maxItems"],
                          "integer": ["minimum", "maximum"],
                          "number": ["minimum", "maximum"]}.get(kind, []):
                assert bound in schema, f"{path}: no {bound} in {schema}"
        if isinstance(schema.get("items"), dict):
            check(schema["items"], path + "/*")
        for key, value in schema.get("properties", {}).items():
            check(value, f"{path}/{key}")
        others = schema.get("additionalProperties")
        if isinstance(others, dict):
            assert "maxProperties" in schema, f"{path}: no maxProperties"
            check(others, path + "/*")
    check(context.world.server.get("/schema/cfg"), "")


@step('the schema describes every value of "{path:Path}"')
def step_all_described(context, path):
    def check(schema, value, at):
        assert schema.get("description") or "properties" in schema, at
        if isinstance(value, dict) and "properties" in schema:
            for key, member in value.items():
                assert key in schema["properties"], f"{at}/{key}"
                check(schema["properties"][key], member, f"{at}/{key}")
        elif isinstance(value, list) and "items" in schema:
            for member in value:
                check(schema["items"], member, f"{at}/*")
    server = context.world.server
    value = server.value(path)
    assert value, path
    check(server.get(f"/schema{path}"), value, path)


# Requests in detail


@step("a client sends {method:Method} {path:Path}")
def step_request(context, method, path):
    send(context, method, path)


@step("a client sends {method:Method} {path:Path} with the body {body}")
def step_request_body(context, method, path, body):
    send(context, method, path, raw=body.encode())


@step("a client sends {method:Method} {path:Path} with the header"
      " {name}: {value}")
def step_request_header(context, method, path, name, value):
    send(context, method, path, headers={name: value})


@step("a client sends {method:Method} {path:Path} with If-Match {value}"
      " and the body {body}")
def step_request_match(context, method, path, value, body):
    if value == "the noted revision":
        value = context.world.noted["revision"]
    send(context, method, path, raw=body.encode(), headers={"If-Match": value})


@step("a client sends {method:Method} {path:Path} with a body of {depth:d}"
      " objects inside each other")
def step_request_deep(context, method, path, depth):
    send(context, method, path,
         raw=b'{"a":' * (depth - 1) + b"{}" + b"}" * (depth - 1))


@step("a client sends {method:Method} {path:Path} with a body of"
      " {count:d} bytes")
def step_request_large(context, method, path, count):
    try:
        send(context, method, path, raw=b" " * (count - 2) + b"{}")
    except (BrokenPipeError, ConnectionResetError):
        context.world.answer = world.Answer(413, None, {})


@step("a browser opens the page {path:Path} of the server")
def step_page(context, path):
    """With the files that the page names."""
    server = context.world.server

    def load(name):
        with urllib.request.urlopen(
                f"http://{server.address}:4516{name}", timeout=10) as answer:
            return answer.headers, gzip.decompress(answer.read()).decode()
    try:
        headers, text = load(path)
    except urllib.error.HTTPError as error:
        raise AssertionError(f"{path}: {error}; is the web app built in "
                             "(flutter/build_web.sh)?") from error
    names = re.findall(r'src="([^":]+)"', text)
    context.world.noted["page"] = (
        headers, text, {name: load(f"/{name}") for name in names})


@step("it gets the web app")
def step_web_app(context):
    headers, text, files = context.world.noted["page"]
    assert headers["Content-Type"].startswith("text/html"), headers
    assert "<title>WSC Server</title>" in text, text
    assert files and all(content for _, content in files.values()), files


@step("the answer has the status {status:d}")
def step_status(context, status):
    assert context.world.answer.status == status, context.world.answer


@step("the answer has the status {status:d} and the code {code:w}")
def step_status_code(context, status, code):
    answer = context.world.answer
    assert answer.status == status, answer
    assert answer.body["error"]["code"] == code, answer


@step('the answer has "{pointer:Path}" with the value {value:Json}')
def step_answer_value(context, pointer, value):
    now = pick(context.world.answer.body, pointer)
    assert now == value, context.world.answer


@step('the answer has a text in "{pointer:Path}"')
def step_answer_text(context, pointer):
    now = pick(context.world.answer.body, pointer)
    assert isinstance(now, str) and now, context.world.answer


@step("the answer has no header {name}")
def step_no_header(context, name):
    assert name.lower() not in context.world.answer.headers, (
        context.world.answer)


@step("the answer has the server's ID in the header {name}")
def step_id_header(context, name):
    server_id = context.world.server.get("/info/server/id")
    assert context.world.answer.headers.get(name.lower()) == server_id, (
        context.world.answer)


@step("a client notes the revision of the settings")
def step_note_revision(context):
    answer = context.world.server.request("GET", "/cfg")
    context.world.noted["revision"] = answer.headers["etag"]


@step("the revision is {count:d} higher")
def step_revision(context, count):
    now = context.world.server.request("GET", "/cfg").headers["etag"]
    before = context.world.noted["revision"]
    assert int(now.strip('"')) == int(before.strip('"')) + count, (before, now)


@step('a client notes "{path:Path}"')
def step_note(context, path):
    context.world.noted[path] = context.world.server.value(path)


@step('"{path:Path}" is as noted')
def step_as_noted(context, path):
    now = context.world.server.value(path)
    assert now == context.world.noted[path], (context.world.noted[path], now)


@step('"{path:Path}" is no longer as noted')
def step_not_as_noted(context, path):
    server = context.world.server
    world.eventually(lambda: server.value(path) != context.world.noted[path],
                     f"it is still {context.world.noted[path]}")


@step('the answer has the noted revision as "expected"'
      ' and the present one as "actual"')
def step_expected_actual(context):
    params = context.world.answer.body["error"]["params"]
    now = context.world.server.request("GET", "/cfg").headers["etag"]
    assert [str(params["expected"]), str(params["actual"])] == [
        context.world.noted["revision"].strip('"'), now.strip('"')], params


@step('"/state/last_updated" is the time of this event')
def step_last_updated(context):
    def updated():
        text = context.world.server.get("/state/last_updated")
        assert text.endswith("+00:00"), text
        if text == context.world.changed_at:
            return None
        # Python reads at most 6 digits of the seconds.
        at = datetime.datetime.fromisoformat(
            re.sub(r"(\.\d{6})\d+", r"\1", text))
        late = at.timestamp() - (
            time.time() - (time.monotonic() - context.world.event))
        return text if abs(late) < 1.5 else None
    context.world.changed_at = world.eventually(
        updated, "it is not the time of the event")


@step('"/server/name" is the host name of the computer')
def step_host_name(context):
    name = context.world.server.value("/server/name")
    assert name == socket.gethostname().split(".")[0], name


# The stream of changes


class Stream:
    """A client that follows the stream; keeps the events and comments."""

    def __init__(self, server, read=True, buffer=None):
        self.changed = threading.Condition()
        self.events = []     # (time, event)
        self.comments = []   # their times
        self.ended = False
        self._connection = http.client.HTTPConnection(server.address, 4516, 30)
        if buffer:  # small, so that a client that does not read falls behind
            sock = socket.socket()
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, buffer)
            sock.connect((server.address, 4516))
            self._connection.sock = sock
        self._connection.request("GET", "/api/v1/events")
        self.answer = self._connection.getresponse()
        self._read = threading.Thread(target=self._run, daemon=True)
        if read and self.answer.status == 200:
            self._read.start()

    def _run(self):
        try:
            while line := self.answer.readline():
                now = time.monotonic()
                with self.changed:
                    if line.startswith(b"data: "):
                        self.events.append((now, json.loads(line[6:])))
                    elif line.startswith(b":") and b"open" not in line:
                        self.comments.append(now)
                    self.changed.notify_all()
        except (OSError, ValueError, AttributeError,
                http.client.HTTPException):
            pass  # closed at the end of the scenario
        with self.changed:
            self.ended = True
            self.changed.notify_all()

    def read_on(self):
        self._read.start()

    def find(self, condition, seconds=world.WAIT):
        def found():
            return next(((t, e) for t, e in self.events if condition(e)), None)
        with self.changed:
            return self.changed.wait_for(found, seconds)

    def close(self):
        if self._connection.sock:
            self._connection.sock.close()
        self._connection.close()


def follow(context, **more):
    stream = Stream(context.world.server, **more)
    context.world.on_end(stream.close)
    return stream


@step("a client follows the stream of changes")
def step_follow(context):
    context.world.streams["one"] = follow(context)
    assert context.world.streams["one"].answer.status == 200


@step("{count:d} clients follow the stream of changes")
def step_follow_many(context, count):
    for _ in range(count):
        assert follow(context).answer.status == 200


@step("one more client asks for the stream of changes")
def step_follow_more(context):
    answer = follow(context).answer
    context.world.answer = world.Answer(
        answer.status, json.loads(answer.read()), dict(answer.getheaders()))


@step("the client gets an event of {tree:w} at {path:Path} with the patch"
      " {patch:Json}")
def step_event(context, tree, path, patch):
    stream = context.world.streams["one"]
    found = stream.find(lambda e: (e["tree"], e["path"], e["patch"]) ==
                        (tree, path, patch))
    assert found, stream.events
    context.world.noted["event"] = found


@step("the event has the revision of the settings")
def step_event_revision(context):
    revision = context.world.answer.headers["etag"].strip('"')
    assert context.world.noted["event"][1]["revision"] == int(revision)


@step("the event has no revision")
def step_event_no_revision(context):
    assert "revision" not in context.world.noted["event"][1]


@step("the event came {first:g} to {last:g} seconds after the change")
def step_event_time(context, first, last):
    after = context.world.noted["event"][0] - context.world.event
    assert first <= after <= last, f"after {after:.3f} seconds"


@step("the client got {least:d} to {most:d} events of {tree:w} at"
      " {path:Path}")
def step_event_count(context, least, most, tree, path):
    count = len([e for _, e in context.world.streams["one"].events
                 if (e["tree"], e["path"]) == (tree, path)])
    assert least <= count <= most, count


def trees(server):
    return {tree: server.get(f"/{tree}") for tree in ("cfg", "state", "info")}


@step("a client follows the stream of changes, and loads all trees")
def step_follow_load(context):
    step_follow(context)
    context.world.noted["trees"] = trees(context.world.server)


def apply(value, patch):
    """RFC 7396."""
    if not isinstance(patch, dict):
        return patch
    value = dict(value) if isinstance(value, dict) else {}
    for key, part in patch.items():
        if part is None:
            value.pop(key, None)
        else:
            value[key] = apply(value.get(key), part)
    return value


def without_nulls(value):
    if isinstance(value, dict):
        return {k: without_nulls(v) for k, v in value.items() if v is not None}
    return value


@step("the client has the present trees after it applied the patch of each"
      " event")
def step_apply(context):
    def applied():
        loaded = context.world.noted["trees"]
        for _, event in list(context.world.streams["one"].events):
            loaded = apply(loaded, {event["tree"]: world.nested(
                event["path"], event["patch"])})
        return without_nulls(loaded)

    def present():
        return without_nulls(trees(context.world.server))
    assert context.world.streams["one"].events
    world.eventually(lambda: applied() == present(),
                     lambda: f"{applied()}\nis not\n{present()}")


@step("nothing changes for {seconds:d} seconds")
def step_wait(context, seconds):
    begin = time.monotonic()
    time.sleep(seconds)
    context.world.noted["meanwhile"] = begin, time.monotonic()


@step("the client got a comment each 15 seconds")
def step_comments(context):
    stream = context.world.streams["one"]
    times = stream.comments
    assert len(times) == 2 and 14.5 < times[1] - times[0] < 15.5, (
        times, stream.events)


@step("a client follows the stream of changes, but does not read it")
def step_follow_blind(context):
    context.world.streams["one"] = follow(context, read=False, buffer=4096)


@step('a client changes "{path:Path}" {count:d} times, with lists of'
      ' {length:d} entries')
def step_change_often(context, path, count, length):
    for i in range(count):
        step_change(context, path, [{
            "address": "audio.level", "message": "param",
            "path": f"/{i}"}] * length)
        step_accepted(context)


@step("the client reads the stream again")
def step_read_again(context):
    context.world.streams["one"].read_on()


@step("its stream ends")
def step_stream_ends(context):
    stream = context.world.streams["one"]
    with stream.changed:
        assert stream.changed.wait_for(lambda: stream.ended, 30), (
            f"{len(stream.events)} events")


# Restarts


@step("a client restarts the server")
def step_restart(context):
    server = context.world.server
    context.world.answer = answer = server.request("POST", "/restart")
    assert answer.status == 202, answer

    def restarted():
        try:
            return (server.get("/info/server/generation") >=
                    answer.body["generation"])
        except (OSError, http.client.HTTPException):
            return False  # the API restarts too
    world.eventually(restarted, "the server does not restart")
    context.world.event = time.monotonic()


@step('"/info/server/last_restart" has an error with "{text}"')
def step_failed_start(context, text):
    last = context.world.server.get("/info/server/last_restart")
    assert last and text in last["error"] and last["at"], last
