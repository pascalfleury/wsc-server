"""What the server tells about itself: sessions and counters."""

import datetime

from behave import step

import world


@step('"/info/sessions" has a session over {transport:w} from {address} that'
      " began now")
def step_session(context, transport, address):
    session, = context.world.server.value("/info/sessions")
    since = datetime.datetime.fromisoformat(session["since"])
    now = datetime.datetime.now(datetime.timezone.utc)
    assert session["transport"] == transport, session
    assert session["peer"].rsplit(":", 1)[0] == address, session
    assert since.utcoffset() == datetime.timedelta(0) and (
        abs((now - since).total_seconds()) < 5), session


@step('in "{path:Path}" "sent" is "updates" less "coalesced", with the'
      ' "repeats" added')
def step_stream_counters(context, path):
    now = context.world.server.value(path)
    assert now["sent"] == (
        now["updates"] - now["coalesced"] + now["repeats"]), now


@step('"{path:Path}" is the number of packets that {output:Output} got')
def step_sent_counter(context, path, output):
    server = context.world.server
    # The stream goes on: the packets before and after the question.
    before = len(context.world.sent(output))
    now = server.value(path)
    world.eventually(lambda: len(context.world.sent(output)) >= now,
                     lambda: (now, len(context.world.sent(output))), 0.5)
    assert before <= now, (before, now)


@step('"{path:Path}" counts the updates of {count:d} streams, and {others:d}'
      ' updates under "other"')
def step_other_streams(context, path, count, others):
    server = context.world.server

    def right():
        now = dict(server.value(path))
        other = now.pop("other", {"updates": 0})["updates"]
        named = [s for streams in now.values() for s in streams.values()]
        return other == others and [s["updates"] for s in named] == [1] * count
    world.eventually(right, lambda: server.value(path))
