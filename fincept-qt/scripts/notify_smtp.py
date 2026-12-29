"""Send one plain-text e-mail over SMTP for the Email notification provider
(src/services/notifications/providers/EmailProvider.cpp, run via PythonRunner).

Input: one JSON object on stdin -- never argv, it carries the SMTP password:
    {"host", "port", "user", "password", "from", "to", "subject", "body"}
"to" may list several addresses separated by commas or semicolons. An optional
"message_id" ("<id@domain>") is sent as the Message-ID header.

Transport: port 465 uses implicit TLS (SMTP_SSL); any other port is plain SMTP
upgraded with STARTTLS. If the server offers no STARTTLS, the password is only
sent to a server on this machine (127.0.0.1 / ::1 / localhost).

Output: one JSON line on stdout -- {"success": true} or {"error": "<reason>"},
with "temporary": true when the same mail may go through later (server busy,
unreachable, timed out). After a timeout the mail may have arrived all the same:
a caller that repeats it should send the same "message_id".
Standard library only.
"""

import json
import smtplib
import socket
import ssl
import sys
from email.message import EmailMessage
from email.utils import formatdate, make_msgid

_TIMEOUT_S = 30
_LOOPBACK_HOSTS = {"127.0.0.1", "::1", "localhost"}


def _reply(payload, code):
    print(json.dumps(payload))
    return code


def _fail(message, temporary=False):
    payload = {"error": message}
    if temporary:
        payload["temporary"] = True
    return _reply(payload, 1)


def _close(server):
    """Say goodbye. The server has accepted or refused the mail by now, and an odd
    answer to QUIT does not change that."""
    try:
        server.quit()
    except (smtplib.SMTPException, OSError):
        pass


def _try_later(code):
    """SMTP 4xx = "try again later" (greylisting, throttling); 5xx = refused for good."""
    return isinstance(code, int) and 400 <= code < 500


def _smtp_text(exc):
    """Server wording of an SMTP response error, decoded."""
    raw = getattr(exc, "smtp_error", b"")
    if isinstance(raw, bytes):
        raw = raw.decode("utf-8", "replace")
    text = str(raw).strip()
    code = getattr(exc, "smtp_code", None)
    if code and text:
        return "%s %s" % (code, text)
    return text or str(exc)


def main():
    try:
        cfg = json.loads(sys.stdin.read() or "{}")
    except ValueError:
        return _fail("Invalid request")
    if not isinstance(cfg, dict):
        return _fail("Invalid request")

    host = str(cfg.get("host") or "").strip()
    port_text = str(cfg.get("port") or "").strip() or "587"
    user = str(cfg.get("user") or "").strip()
    password = str(cfg.get("password") or "")
    sender = str(cfg.get("from") or "").strip() or user
    recipients = [a.strip() for a in str(cfg.get("to") or "").replace(";", ",").split(",") if a.strip()]

    if not host:
        return _fail("SMTP host is not set")
    try:
        port = int(port_text)
    except ValueError:
        return _fail("SMTP port must be a number")
    if not 1 <= port <= 65535:
        return _fail("SMTP port must be between 1 and 65535")
    if not recipients:
        return _fail("To address is not set")
    if not sender:
        return _fail("Set a From address or a username")

    msg = EmailMessage()
    msg["Subject"] = " ".join(str(cfg.get("subject") or "").split())  # a header is one line
    msg["From"] = sender
    msg["To"] = ", ".join(recipients)
    msg["Date"] = formatdate(localtime=True)
    msg["Message-ID"] = str(cfg.get("message_id") or "").strip() or make_msgid()
    msg.set_content(str(cfg.get("body") or ""))

    context = ssl.create_default_context()
    try:
        if port == 465:
            server = smtplib.SMTP_SSL(host, port, timeout=_TIMEOUT_S, context=context)
        else:
            server = smtplib.SMTP(host, port, timeout=_TIMEOUT_S)
        try:
            server.ehlo()
            if port != 465:
                if server.has_extn("starttls"):
                    server.starttls(context=context)
                    server.ehlo()
                elif user and host.lower() not in _LOOPBACK_HOSTS:
                    return _fail("The server does not offer STARTTLS, so the password would travel "
                                 "unencrypted. Use port 465 (SSL) or a server with STARTTLS.")
            if user:
                server.login(user, password)
            refused = server.send_message(msg, from_addr=sender, to_addrs=recipients)
        finally:
            _close(server)
    except smtplib.SMTPAuthenticationError as exc:
        return _fail("SMTP login failed: " + _smtp_text(exc), _try_later(exc.smtp_code))
    except smtplib.SMTPRecipientsRefused as exc:
        # Every recipient was refused, so nobody has the mail yet.
        return _fail("Recipient refused: " + ", ".join(sorted(exc.recipients)),
                     any(_try_later(code) for code, _ in exc.recipients.values()))
    except smtplib.SMTPSenderRefused as exc:
        return _fail("Sender refused: " + _smtp_text(exc), _try_later(exc.smtp_code))
    except smtplib.SMTPResponseException as exc:
        return _fail("SMTP error: " + _smtp_text(exc), _try_later(exc.smtp_code))
    except smtplib.SMTPServerDisconnected as exc:
        return _fail("SMTP error: " + str(exc), True)
    except smtplib.SMTPException as exc:
        return _fail("SMTP error: " + str(exc))
    except (ssl.SSLEOFError, ssl.SSLZeroReturnError) as exc:
        return _fail("TLS error: " + (getattr(exc, "reason", None) or str(exc)), True)
    except ssl.SSLError as exc:
        return _fail("TLS error: " + (getattr(exc, "reason", None) or str(exc)))
    except (socket.timeout, TimeoutError):
        return _fail("Timed out talking to %s:%d" % (host, port), True)
    except OSError as exc:
        return _fail("Could not connect to %s:%d: %s" % (host, port, exc.strerror or exc), True)

    if refused:
        # The others got it: sending again would only repeat it to them.
        return _fail("Recipient refused: " + ", ".join(sorted(refused)))
    return _reply({"success": True}, 0)


if __name__ == "__main__":
    sys.exit(main())
