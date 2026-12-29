"""notify_smtp.py: which failures the terminal may try again (run: python -m unittest discover -s <this dir>).

The mail server is a fake: nothing leaves this machine.
"""
import contextlib
import io
import json
import os
import smtplib
import socket
import ssl
import sys
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))  # scripts/

import notify_smtp  # noqa: E402

JOB = {"host": "mail.example.com", "port": "587", "user": "u", "password": "p",
       "from": "a@example.com", "to": "b@example.com; c@example.com", "subject": "Alert\nAAPL", "body": "text"}


class FakeServer:
    """Accepts everything unless the test gives it something to raise."""

    def __init__(self, connect=None, login=None, send=None, quit_error=None, refused=None):
        self.connect_error, self.login_error, self.send_error = connect, login, send
        self.quit_error, self.refused = quit_error, refused or {}
        self.sent = []

    def __call__(self, host, port, timeout=None, context=None):
        if self.connect_error:
            raise self.connect_error
        return self

    def ehlo(self):
        return 250, b"ok"

    def has_extn(self, _name):
        return True

    def starttls(self, context=None):
        return 220, b"ready"

    def login(self, _user, _password):
        if self.login_error:
            raise self.login_error

    def send_message(self, msg, from_addr=None, to_addrs=None):
        if self.send_error:
            raise self.send_error
        self.sent.append((msg, from_addr, to_addrs))
        return self.refused

    def quit(self):
        if self.quit_error:
            raise self.quit_error


def run(server, **changes):
    out = io.StringIO()
    job = dict(JOB, **changes)
    with mock.patch.object(notify_smtp.smtplib, "SMTP", server), \
            mock.patch.object(sys, "stdin", io.StringIO(json.dumps(job))), contextlib.redirect_stdout(out):
        code = notify_smtp.main()
    return code, json.loads(out.getvalue())


class NotifySmtp(unittest.TestCase):
    def failure(self, server):
        code, answer = run(server)
        self.assertEqual(code, 1)
        self.assertTrue(answer["error"])
        return answer.get("temporary", False)

    def test_sent(self):
        server = FakeServer()
        self.assertEqual(run(server, message_id="<k1@fincept-terminal>"), (0, {"success": True}))
        msg, sender, to = server.sent[0]
        self.assertEqual(msg["Message-ID"], "<k1@fincept-terminal>")
        self.assertEqual(msg["Subject"], "Alert AAPL")
        self.assertEqual((sender, to), ("a@example.com", ["b@example.com", "c@example.com"]))

    def test_a_message_id_is_made_up_without_one(self):
        server = FakeServer()
        run(server)
        self.assertRegex(server.sent[0][0]["Message-ID"], r"^<.+@.+>$")

    def test_an_odd_goodbye_does_not_undo_an_accepted_mail(self):
        server = FakeServer(quit_error=smtplib.SMTPServerDisconnected("closed"))
        self.assertEqual(run(server), (0, {"success": True}))

    def test_busy_or_unreachable_is_temporary(self):
        for server in (
                FakeServer(connect=socket.timeout("timed out")),
                FakeServer(connect=ConnectionRefusedError(111, "refused")),
                FakeServer(connect=socket.gaierror(11001, "getaddrinfo failed")),
                FakeServer(connect=smtplib.SMTPConnectError(421, b"too busy")),
                FakeServer(connect=ssl.SSLEOFError(8, "EOF")),
                FakeServer(login=smtplib.SMTPAuthenticationError(454, b"4.7.0 try again later")),
                FakeServer(send=smtplib.SMTPServerDisconnected("Connection unexpectedly closed")),
                FakeServer(send=smtplib.SMTPDataError(451, b"greylisted")),
                FakeServer(send=smtplib.SMTPRecipientsRefused({"b@example.com": (450, b"greylisted"),
                                                               "c@example.com": (550, b"unknown")}))):
            self.assertTrue(self.failure(server))

    def test_a_refusal_is_final(self):
        for server in (
                FakeServer(connect=smtplib.SMTPConnectError(554, b"no service")),
                FakeServer(connect=ssl.SSLCertVerificationError(1, "certificate verify failed")),
                FakeServer(login=smtplib.SMTPAuthenticationError(535, b"bad password")),
                FakeServer(send=smtplib.SMTPSenderRefused(550, b"not yours", "a@example.com")),
                FakeServer(send=smtplib.SMTPDataError(552, b"too big")),
                FakeServer(send=smtplib.SMTPRecipientsRefused({"b@example.com": (550, b"unknown")}))):
            self.assertFalse(self.failure(server))

    def test_one_refused_recipient_is_not_sent_to_the_others_again(self):
        self.assertFalse(self.failure(FakeServer(refused={"c@example.com": (450, b"greylisted")})))


if __name__ == "__main__":
    unittest.main()
