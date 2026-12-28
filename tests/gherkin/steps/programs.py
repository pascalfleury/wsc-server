"""Calls of programs, and how the server's program starts, logs and ends."""

import os
import pathlib
import re
import shlex
import signal
import subprocess
import tempfile
import time

from behave import step

import network
import world
import wsc
from links import reply_of

TOOLS = {"wsc-server": world.PROGRAM}
for folder, tool in (("wsc_send", "wsc-send"), ("wsc_load", "wsc-load"),
                     ("usb_dmx_list", "usb_dmx_list")):
    TOOLS[tool] = os.path.join(os.environ["WSC_BUILD"], "tools", folder, tool)


@step('the user calls "{command}"')
def step_call(context, command):
    """On the computer of the server."""
    program, *flags = shlex.split(command)
    begin = time.monotonic()
    with context.world.servers["A"].host.inside():
        done = subprocess.run([TOOLS[program], *flags], capture_output=True,
                              text=True, timeout=60)
    context.world.noted["call"] = done
    context.world.noted["call took"] = time.monotonic() - begin


@step('the call prints "{text}"')
def step_prints(context, text):
    call = context.world.noted["call"]
    assert text in call.stdout + call.stderr, call


@step('the call ends with the code {code:d} and prints "{text}"')
def step_ends(context, code, text):
    assert context.world.noted["call"].returncode == code, (
        context.world.noted["call"])
    step_prints(context, text)


@step('the call fails and prints "{text}"')
def step_fails(context, text):
    assert context.world.noted["call"].returncode > 0, (
        context.world.noted["call"])
    step_prints(context, text)


@step("the call took {least:g} to {most:g} seconds")
def step_took(context, least, most):
    now = context.world.noted["call took"]
    assert least <= now <= most, now


@step("the call ends with the code 0 and prints the version of the project and"
      " of the source")
def step_version(context):
    """Such as "0.4.6+v0.4.6-2-g0c7dce6"."""
    root = pathlib.Path(__file__).parents[3]
    project = re.search(r"project\(wsc_server VERSION (\S+)",
                        (root / "CMakeLists.txt").read_text())[1]
    call = context.world.noted["call"]
    assert call.returncode == 0 and call.stdout.startswith(project + "+"), call


# A simulated server for the tools


def start_server(context, reply=None):
    server = wsc.NextHop(network.HERE)
    server.reply = reply
    context.world.on_end(server.close)
    context.world.next_hop = server
    return server


@step("a WSC server at 10.0.0.9 that does not reply")
def step_mute_server(context):
    start_server(context)


@step("a WSC server at 10.0.0.9 that replies {reply}")
def step_replying_server(context, reply):
    start_server(context, reply_of(reply))


@step("a WSC server at 10.0.0.9 that sends feedback, and then replies {reply}")
def step_feedback_server(context, reply):
    start_server(context, reply_of(reply)).feedback = b'{"source":"osc"}'


@step("this server gets the transport descriptor {data:Bytes}")
def step_descriptor(context, data):
    now = [p.transport for p in context.world.next_hop.packets]
    assert now == [data], [d.hex(" ") for d in now]


@step("this server gets nothing")
def step_no_packet(context):
    assert not context.world.next_hop.packets


# The server's program


@step('the error names "{text}"')
def step_error_names(context, text):
    output = context.world.configure().fail_to_start()
    assert text in output, output


@step('the server program is started without a state directory, with HOME ='
      ' "{home}" and XDG_CONFIG_HOME = "{config}"')
def step_default_state(context, home, config):
    run_with_home(context, home, config)


@step('the server program is started without a state directory, with HOME ='
      ' "{home}" and XDG_CONFIG_HOME = ""')
def step_default_state_unset(context, home):
    run_with_home(context, home, "")


def run_with_home(context, home, config):
    """Absolute paths are below a new directory."""
    folder = tempfile.TemporaryDirectory()
    context.world.on_end(folder.cleanup)
    context.world.noted["home"] = pathlib.Path(folder.name)

    def below(path):
        return folder.name + path if path.startswith("/") else path
    server = context.world.configure()
    server.environment = {"HOME": below(home),
                          "XDG_CONFIG_HOME": below(config)}
    server.has_state_flag = False
    (pathlib.Path(folder.name) / home[1:]).mkdir()
    context.world.start()


@step('the ID of the server is in the file "{file}"')
def step_id_file(context, file):
    path = context.world.noted["home"] / file[1:]
    wanted = context.world.server.value("/info/server/id")
    assert path.read_text().strip() == wanted, path


@step("the state directory has the files {names}")
def step_files(context, names):
    now = sorted(f.name for f in context.world.servers["A"].state.iterdir())
    assert now == names.split(", "), now


@step("the state directory is a file")
def step_state_is_file(context):
    server = context.world.configure()
    server.state = server.state / "file"
    server.state.write_text("")


@step("the server program gets {name:w}")
def step_signal(context, name):
    process = context.world.server.process.process
    process.send_signal(getattr(signal, name))


@step("the server program ends within {seconds:g} seconds with the code"
      " {code:d}")
def step_ends_with(context, seconds, code):
    process = context.world.servers["A"].process.process
    assert process.wait(seconds) == code, process.returncode


# Its log


@step("stderr has \"{text}\"")
def step_stderr(context, text):
    """A second run, which has stdout and stderr apart."""
    server = context.world.server
    server.stop()
    with server.host.inside():
        process = subprocess.Popen(server.command(), stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE, text=True)
    lines = []
    for line in process.stderr:
        lines.append(line)
        if text in line:
            break
    process.send_signal(signal.SIGTERM)
    out, _ = process.communicate(timeout=30)
    assert text in lines[-1], lines
    context.world.noted["stdout"] = out


@step("stdout has nothing")
def step_stdout(context):
    assert context.world.noted["stdout"] == "", context.world.noted["stdout"]


def log_file(context):
    return context.world.servers["A"].state / "wsc.log"


@step('the server logs to a file that has {size:d} bytes already, beside a'
      ' "<file>.1"')
def step_big_log(context, size):
    file = log_file(context)
    file.write_bytes(b"x" * size)
    file.with_suffix(".log.1").write_text("older")
    context.world.configure().flags.append(f"--log_file={file}")


@step("the server logs to a file in a folder that cannot be made")
def step_bad_log(context):
    folder = log_file(context).parent / "file"
    folder.write_text("")
    file = folder / "wsc.log"
    context.world.configure().flags.append(f"--log_file={file}")


@step('the log file has less than {size:d} bytes and says "{text}"')
def step_log_file(context, size, text):
    now = log_file(context).read_text()
    assert len(now) < size and text in now, now[:1000]


@step('the "<file>.1" has the {size:d} bytes')
def step_old_log(context, size):
    """And perhaps the first lines, which still fitted."""
    now = log_file(context).with_suffix(".log.1").read_bytes()
    assert now.startswith(b"x" * size) and len(now) <= 10 << 20, len(now)
