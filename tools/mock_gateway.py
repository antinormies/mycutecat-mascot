#!/usr/bin/env python3
"""Loopback stand-in for the Dream Team gateway, following docs/gateway-api.

The last user message picks the behaviour: "!403", "!502", "!flaky", "!midfail",
"!drop", "!slow"; anything else gets a canned, tagged reply. Never contacts the
real gateway. Usage: mock_gateway.py [port] [--no-chat]
"""
import json, sys, threading, time, uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

KEY = "0" * 40
CHAT = "--no-chat" not in sys.argv
SEEN = {"flaky": 0, "requests": []}
REPLIES = {
    "sad": "[emotion:sad][action:cry] Oh no... [action:heart][emotion:affectionate] I'm here for you, okay?",
    "sing": "[emotion:excited][action:sing] La la laa~ This one is for you!",
    "think": "[emotion:thinking][action:think][look:up] Hmm, let me see... [action:idea][emotion:excited] Oh! I know!",
}
DEFAULT = "[emotion:happy][action:wave] Hiya! I'm so glad you're here. [action:nod][look:user] Want to hear a song, or should I just keep you company?"


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def reply(self, status, body):
        data = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def fail(self, status, code, message):
        self.reply(status, {"code": code, "message": message, "requestId": str(uuid.uuid4())})

    def authorised(self):
        if self.headers.get("X-App-Client-Key") == KEY:
            return True
        self.fail(401, "UNAUTHENTICATED", "missing app client key")
        return False

    def do_GET(self):
        if self.path == "/seen":
            return self.reply(200, SEEN)
        if not self.authorised():
            return
        if self.path != "/v1/capabilities":
            return self.fail(404, "NOT_FOUND", "no such path")
        self.reply(200, {"revision": "x", "capabilities": [], "abilities": [{"id": "llm"}] if CHAT else []})

    def event(self, name, data):
        self.chunk(f"event: {name}\ndata: {json.dumps(data)}\n\n".encode())

    def chunk(self, data):
        self.wfile.write(b"%x\r\n%s\r\n" % (len(data), data))
        self.wfile.flush()

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if not self.authorised():
            return
        try:
            uuid.UUID(body["requestId"])
        except (KeyError, ValueError):
            return self.fail(400, "INVALID_REQUEST", "requestId must be a UUID")
        if not CHAT:
            return self.fail(403, "CAPABILITY_NOT_IN_PLAN", "app client is not allowed to use the llm ability")
        messages = body.get("messages") or []
        if not 1 <= len(messages) <= 64 or any(
            m.get("role") not in ("system", "user", "assistant") or not m.get("text", "").strip() for m in messages
        ):
            return self.fail(400, "INVALID_REQUEST", "bad messages")
        if sum(len(m["text"].encode()) for m in messages) > 16000:
            return self.fail(422, "PAYLOAD_TOO_LARGE", "text too large")
        SEEN["requests"].append(body)
        ask = messages[-1]["text"]
        if "!403" in ask:
            return self.fail(403, "CAPABILITY_NOT_IN_PLAN", "app client is not allowed to use the llm ability")
        if "!502" in ask:
            SEEN["502"] = SEEN.get("502", 0) + 1
            return self.fail(502, "UPSTREAM_ERROR", "provider failed")
        if "!flaky" in ask:
            SEEN["flaky"] += 1
            if SEEN["flaky"] < 3:
                return self.fail(502, "UPSTREAM_ERROR", "provider failed")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        try:
            self.event("meta", {"requestId": body["requestId"], "capability": "llm"})
            text = next((r for k, r in REPLIES.items() if k in ask.lower()), DEFAULT)
            delay = 1.0 if "!slow" in ask else 0.02
            for i in range(0, len(text), 7):
                if i == 21:
                    self.chunk(b": ping\n\n")
                if i >= 35 and "!midfail" in ask:
                    self.event("error", {"code": "UPSTREAM_ERROR", "message": "stream failed"})
                    return self.chunk(b"")
                if i >= 35 and "!drop" in ask:
                    self.close_connection = True
                    return self.connection.shutdown(2)
                self.event("delta", {"text": text[i : i + 7]})
                time.sleep(delay)
            self.event("usage", {"inputTokens": 1, "outputTokens": 1, "creditsCharged": 0})
            self.event("done", {"finishReason": "stop"})
            self.wfile.write(b"0\r\n\r\n")
        except (BrokenPipeError, ConnectionResetError):
            SEEN["hangups"] = SEEN.get("hangups", 0) + 1


if __name__ == "__main__":
    port = int(next((a for a in sys.argv[1:] if a.isdigit()), 8917))
    ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()
