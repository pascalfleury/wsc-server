"""Hooks of behave: the private networks, and a new world for each scenario."""

import contextlib
import io
import sys

import network
import step_types
from world import World

step_types.register()  # before the steps are loaded


def before_all(context):
    network.create()


def before_scenario(context, scenario):
    context.world = World()
    # behave takes the first step that matches, and says nothing of others.
    kinds = context._runner.step_registry.steps.values()
    steps = {id(m): m for kind in kinds for m in kind}
    assert steps
    for step in scenario.all_steps:
        found = [m.pattern for m in steps.values() if m.match(step.name)]
        assert len(found) < 2, (step.name, found)


def after_scenario(context, scenario):
    log = io.StringIO()
    stopped = False
    try:
        with contextlib.redirect_stderr(log):
            context.world.close()
        stopped = True
    finally:
        if not stopped or scenario.status.has_failed():
            print(log.getvalue(), file=sys.__stderr__)
