"""Hooks of behave: the private networks, and a new world for each scenario."""

import contextlib
import io
import sys

import network
from world import World


def before_all(context):
    context.hosts = network.create()


def before_scenario(context, scenario):
    context.world = World(context.hosts)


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
