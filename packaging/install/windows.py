# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

"""The installer's windows. zenity opens them; without it kdialog, and for messages a notification.

build_installer.py also puts this file in front of the bootstrap, so it stands alone.
"""

from contextlib import contextmanager, suppress
import os
import subprocess

TITLE = "VideoFrameVR"
ZENITY = ["zenity", "--title", TITLE, "--width", "460"]
# By default zenity exits with 1 both for Cancel and when it can't open a window.
ANSWERS = {"ZENITY_OK": "0", "ZENITY_CANCEL": "10", "ZENITY_ESC": "11", "ZENITY_EXTRA": "12"}


class NoWindow(Exception):
    """No program could open the window. Holds what each of them said."""


def _open(*programs):
    """Try each (command, exit codes of an opened window). Returns the first result that is one."""
    problems = []
    for command, opened in programs:
        try:
            result = subprocess.run(command, env={**os.environ, **ANSWERS}, capture_output=True, errors="replace")
        except OSError as error:
            problems.append(str(error))
            continue
        if result.returncode in opened:
            return result
        problems.append(f"{command[0]} ended with {result.returncode}: {result.stderr.strip()}")
    raise NoWindow("\n".join(problems))


def message(text, error=False):
    """Returns once the person has seen it. Raises NoWindow."""
    _open((ZENITY + ["--error" if error else "--info", "--no-markup", "--text", text], (0, 10, 11)),
          (["kdialog", "--title", TITLE, "--error" if error else "--msgbox", text], (0, 2)),
          (["notify-send", "--urgency", "critical", TITLE, text], (0,)))  # critical: stays until it's closed


def ask(text, action, cancel, extra=None, default_cancel=False):
    """Returns 'ok', 'cancel' or 'extra'. Raises NoWindow."""
    zenity = ZENITY + ["--question", "--no-markup", "--text", text, "--ok-label", action, "--cancel-label", cancel]
    zenity += (["--extra-button", extra] if extra else []) + (["--default-cancel"] if default_cancel else [])
    kdialog = ["kdialog", "--title", TITLE]
    if default_cancel:
        # A list, because Enter always means Yes with kdialog's buttons. It prints the choice.
        kdialog += ["--default", cancel, "--menu", text, "ok", action, "cancel", cancel]
        kdialog += ["extra", extra] if extra else []
    else:
        kdialog += ["--yes-label", action, "--no-label", extra or cancel, "--cancel-label", cancel,
                    "--yesnocancel" if extra else "--yesno", text]
    result = _open((zenity, (0, 10, 11, 12)), (kdialog, (0, 1, 2)))
    output = result.stdout.strip()
    if result.args is kdialog:
        if default_cancel:
            return output or "cancel"
        return ("ok", "extra" if extra else "cancel", "cancel")[result.returncode]
    if extra and output == extra:
        return "extra"
    return "ok" if result.returncode == 0 else "cancel"


@contextmanager
def progress(text):
    """A progress bar and the function that moves it. The work goes on without it if it can't open or is closed."""
    try:
        window = subprocess.Popen(ZENITY + ["--progress", "--text", text, "--no-cancel", "--auto-close",
                                            "--percentage", "0"], stdin=subprocess.PIPE, text=True)
    except OSError:
        yield lambda fraction: None
        return
    shown = [0]

    def report(fraction):
        if int(fraction * 100) != shown[0]:
            shown[0] = int(fraction * 100)
            with suppress(OSError):
                window.stdin.write(f"{shown[0]}\n")
                window.stdin.flush()
    try:
        yield report
    finally:
        with suppress(OSError):
            window.stdin.close()
        window.wait()
