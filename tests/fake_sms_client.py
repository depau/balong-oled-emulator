#!/usr/bin/env python3
"""Stands for sms_webhook_client, that accesses the messages stored by the router. Its files are in the current directory:

- sms.json: the messages, newest first. It's created with some examples if missing. The fields of each one are optional.
- sms_mode: makes the requests fail, see below. A mode may be followed by the only function that it applies to.
- sms_calls: the received requests, with the index of the message or the page and its size.
"""

import json
import re
import sys
import time
from pathlib import Path

# The actual client reads the response only once, into a buffer of this size
MAX_RESPONSE = 8190

LONG_TEXT = """Dear customer, your plan (Giga 150) renews on 24/12 for 9.99€ & it's active.

Details: https://www.example.com/a/very/long/address/that/does/not/fit?on=one&line=true
Perché no? <Reply STOP to opt out>
""" + "This text is much longer than the screen. " * 5 + "The end."


def examples():
    messages = [
        {"phone": "Bank", "content": "Your code is 1234", "unread": True},
        {"phone": "Operator", "content": LONG_TEXT, "unread": True},
        {"phone": "+390000000003", "content": ""},
    ]
    messages += [{"phone": f"+39{i:010}", "content": f"Message {i}"} for i in range(4, 36)]
    return messages


def escape(text):
    entities = {"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&apos;"}
    entities |= {"(": "&#40;", ")": "&#41;", "/": "&#x2F;"}
    return "".join(entities.get(c, c) for c in text)


def load():
    path = Path("sms.json")
    messages = json.loads(path.read_text()) if path.exists() else examples()
    for i, message in enumerate(messages):
        message.setdefault("index", 40000 + len(messages) - 1 - i)
    return messages


def element(xml, name):
    return int(re.search(f"<{name}>(\\d+)</{name}>", xml)[1])


def respond(function, request):
    messages = load()
    if function == "sms-count":
        unread = sum(m.get("unread", False) for m in messages)
        return f"\n\t<LocalUnread>{unread}</LocalUnread>\n\t<LocalInbox>{len(messages)}</LocalInbox>\n"
    if function == "sms-list":
        size = element(request, "ReadCount")
        start = (element(request, "PageIndex") - 1) * size
        page = messages[start : start + size]
        items = "".join(
            f"\t\t<Message>\n\t\t\t<Smstat>{int(not m.get('unread', False))}</Smstat>\n"
            f"\t\t\t<Index>{m['index']}</Index>\n\t\t\t<Phone>{escape(m['phone'])}</Phone>\n"
            f"\t\t\t<Content>{escape(m['content'])}</Content>\n\t\t\t<Date>2025-12-24 10:20:30</Date>\n"
            f"\t\t\t<Sca></Sca>\n\t\t\t<SaveType>0</SaveType>\n\t\t</Message>\n"
            for m in page
        )
        return f"\n\t<Count>{len(page)}</Count>\n\t<Messages>\n{items}\t</Messages>\n"

    index = element(request, "Index")
    if function == "set-read":
        for message in messages:
            if message["index"] == index:
                message["unread"] = False
    elif function == "delete-sms":
        messages = [m for m in messages if m["index"] != index]
    else:
        sys.exit(f"unknown function {function}")
    Path("sms.json").write_text(json.dumps(messages))
    return "OK"


def main():
    api, function, method, request = sys.argv[1:]
    assert api == "sms" and method == ("1" if function == "sms-count" else "2")
    with open("sms_calls", "a") as calls:
        print(function, *re.findall(r"<(?:PageIndex|ReadCount|Index)>(\d+)<", request), file=calls)

    mode = Path("sms_mode").read_text().split() if Path("sms_mode").exists() else []
    if len(mode) == 1 or mode[1:] == [function]:
        if mode[0] == "hang":
            time.sleep(1000)
        if mode[0] == "exit":
            sys.exit("Can't open socket")
        if mode[0] == "garbage":
            return print("<html>Not found</html>")
        if mode[0] == "error":
            return print('<?xml version="1.0" encoding="UTF-8"?>\r\n<error>\r\n<code>100005</code>\r\n</error>\r\n')

    xml = f'<?xml version="1.0" encoding="utf-8"?>\r\n<response>{respond(function, request)}</response>\n'
    sys.stdout.buffer.write(xml.encode()[:MAX_RESPONSE] + b"\n")


main()
