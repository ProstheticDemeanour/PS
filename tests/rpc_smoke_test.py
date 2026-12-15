"""
End-to-end check of `psc --rpc` over real stdin/stdout, no UI involved.

Usage: python rpc_smoke_test.py PATH_TO_PSC DATA_DIR [SCHEMA_DIR]

Speaks the frame protocol directly (u32 json_len | u32 bin_len | json | bin,
little-endian, json padded to a multiple of 8). When SCHEMA_DIR is given and the
`jsonschema` package is installed, every result is validated against
schema/<method>.result.json.
"""
import json
import os
import struct
import subprocess
import sys
import time

psc_path, data_dir = sys.argv[1], sys.argv[2]
schema_dir = sys.argv[3] if len(sys.argv) > 3 else None
try:
    import jsonschema
except ImportError:
    jsonschema = None

failures = []

def check(condition, description):
    print(("PASS  " if condition else "FAIL  ") + description)
    if not condition:
        failures.append(description)

def encode(message, binary=b""):
    text = json.dumps(message).encode()
    text += b" " * (-len(text) % 8)
    return struct.pack("<II", len(text), len(binary)) + text + binary

def read_exactly(stream, count):
    data = b""
    while len(data) < count:
        chunk = stream.read(count - len(data))
        if not chunk:
            raise EOFError("core closed stdout")
        data += chunk
    return data

def read_frame(stream):
    json_len, bin_len = struct.unpack("<II", read_exactly(stream, 8))
    message = json.loads(read_exactly(stream, json_len))
    return message, read_exactly(stream, bin_len), json_len

def start():
    return subprocess.Popen([psc_path, "--rpc", "--data-dir", data_dir],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)

def send(process, message, binary=b""):
    process.stdin.write(encode(message, binary))
    process.stdin.flush()

def call(process, request_id, method, params=None):
    """Returns (reply, binary, progress_notifications)."""
    send(process, {"jsonrpc": "2.0", "id": request_id, "method": method, "params": params or {}})
    progress = []
    while True:
        message, binary, json_len = read_frame(process.stdout)
        check_alignment = json_len % 8 == 0
        if not check_alignment:
            failures.append("json_len not a multiple of 8")
        if message.get("method") == "progress":
            progress.append(message["params"])
            continue
        reply = Reply(message)
        reply.method = method
        return reply, binary, progress

class Reply(dict):
    """A reply message. Asking an error reply for its result reports the error and stops."""
    method = "?"

    def __missing__(self, key):
        if key == "result" and "error" in self:
            print(f"FAIL  {self.method}: core replied with error {self['error']}")
            sys.exit(1)
        raise KeyError(key)

def result_of(reply, description):
    """Returns reply['result'], or records a failure that shows the core's error message."""
    if "result" in reply:
        return reply["result"]
    failures.append(f"{description}: core replied with error {reply.get('error')}")
    print(f"FAIL  {description}: core replied with error {reply.get('error')}")
    return None

def validate(method, result):
    if not (jsonschema and schema_dir):
        return
    with open(os.path.join(schema_dir, method + ".result.json")) as handle:
        schema = json.load(handle)
    try:
        jsonschema.validate(result, schema)
        check(True, f"{method} result matches its schema")
    except jsonschema.ValidationError as problem:
        check(False, f"{method} result matches its schema: {problem.message}")

core = start()

# ---- hello ---------------------------------------------------------------------
reply, _, _ = call(core, 1, "hello")
check(reply["result"]["protocol"] == 1, "hello reports protocol 1")
check({"transmission.compute", "transmission.sweep", "conductors.list", "conductors.get",
       "line.list", "hello"} <= set(reply["result"]["methods"]), "hello lists every method")
validate("hello", reply["result"])

# ---- compute ---------------------------------------------------------------------
reply, _, _ = call(core, 2, "transmission.compute")
result = result_of(reply, "default compute")
validate("transmission.compute", result)
# The expected default voltage is read from the data folder's own base file, so the test
# does not depend on which version of base_line.linetool is installed.
base_file_path = os.path.join(data_dir, "base_line.linetool")
with open(base_file_path) as base_handle:
    expected_voltage = json.load(base_handle)["setup"]["voltageKV"]
check(result["inputs"]["voltage"] == expected_voltage, f"default voltage equals the base file ({expected_voltage} kV)")
check(result["results"]["inductanceMhPerKm"] > 0, "default inductance is positive")
check(any("GMR/radius" in w for w in result["warnings"]), "default run warns about the base file GMR")

reply, _, _ = call(core, 3, "transmission.compute", {"conductor": "Venus", "voltage": 220, "bundleNo": 2})
result_of(reply, "compute with conductor Venus")
if "result" not in reply:
    print("      (is there a 'Venus' conductor in your conductors json? change the name in this test if not)")
    sys.exit(1)
check(reply["result"]["inputs"]["voltage"] == 220 and reply["result"]["inputs"]["bundleNo"] == 2,
      "overrides are applied after the conductor")
check(abs(reply["result"]["inputs"]["ds"] - 0.0130468) < 1e-6, "conductor sets the GMR")
check(reply["result"]["source"]["overrides"] == ["voltage", "bundle-no"] or
      sorted(reply["result"]["source"]["overrides"]) == ["bundle-no", "voltage"], "applied overrides are reported")

reply, _, _ = call(core, 40, "line.list")
if "test_220" in reply["result"]["lines"]:
    reply, _, _ = call(core, 4, "transmission.compute", {"line": "test_220"})
    check(reply["result"]["inputs"]["length"] == 60 and "Iodine" in reply["result"]["source"]["conductor"],
          "a named line definition is layered over the base file")
else:
    print("SKIP  data/lines/test_220.json is not in this data folder")

# ---- sweep -----------------------------------------------------------------------
reply, binary, progress = call(core, 5, "transmission.sweep",
                               {"variable": "length", "from": 10, "to": 400, "pointCount": 300})
result = reply["result"]
validate("transmission.sweep", result)
buffers = {b["name"]: b for b in result["buffers"]}
check(all(b["offset"] % 8 == 0 for b in result["buffers"]), "every buffer offset is a multiple of 8")
check(sum(b["length"] for b in result["buffers"]) == len(binary), "buffer lengths add up to the binary section")
x = struct.unpack_from("<300d", binary, buffers["x"]["offset"])
check(x[0] == 10 and abs(x[-1] - 400) < 1e-9, "x runs from 10 to 400 km")
check(len(progress) >= 1 and progress[-1]["frac"] == 1.0 and progress[0]["id"] == 5, "progress notifications arrive, ending at 1.0")
charging = struct.unpack_from("<300d", binary, buffers["chargingMvar"]["offset"])
check(charging[-1] > charging[0] > 0, "charging grows with length")
single, _, _ = call(core, 6, "transmission.compute", {"length": 100})
index = min(range(300), key=lambda i: abs(x[i] - 100))
check(abs(charging[index] - single["result"]["results"]["chargingMvar"] * x[index] / 100) < 1e-6,
      "sweep point agrees with transmission.compute")

# ---- catalogue -------------------------------------------------------------------
reply, _, _ = call(core, 7, "conductors.list", {"type": "AAC"})
validate("conductors.list", reply["result"])
check(len(reply["result"]["conductors"]) > 0, "conductors.list returns AAC conductors")
reply, _, _ = call(core, 8, "conductors.get", {"codename": "venus"})
validate("conductors.get", reply["result"])
check(reply["result"]["conductor"]["codename"] == "Venus", "conductors.get is case-insensitive")
reply, _, _ = call(core, 9, "line.list")
validate("line.list", reply["result"])
check(isinstance(reply["result"]["lines"], list), "line.list returns a list of line names")

# ---- errors ----------------------------------------------------------------------
reply, _, _ = call(core, 10, "no.such.method")
check(reply["error"]["code"] == -32601, "unknown method gives -32601")
reply, _, _ = call(core, 11, "transmission.compute", {"conductor": "Nope"})
check(reply["error"]["code"] == -32002 and "Nope" in reply["error"]["message"], "unknown conductor gives -32002 naming it")
reply, _, _ = call(core, 12, "transmission.compute", {"voltag": 1})
check(reply["error"]["code"] == -32002, "misspelled parameter gives -32002")
reply, _, _ = call(core, 13, "transmission.sweep", {"variable": "length", "from": 1, "to": 2, "pointCount": 1})
check(reply["error"]["code"] == -32002, "pointCount below 2 gives -32002")
core.stdin.write(struct.pack("<II", 8, 0) + b"{not js}"); core.stdin.flush()
message, _, _ = read_frame(core.stdout)
check(message["error"]["code"] == -32700, "invalid JSON gives -32700 and the stream stays usable")
reply, _, _ = call(core, 14, "hello")
check("result" in reply, "core still answers after a parse error")

# ---- cancel ----------------------------------------------------------------------
big = {"variable": "length", "from": 1, "to": 500, "pointCount": 100000}
core.stdin.write(encode({"jsonrpc": "2.0", "id": 20, "method": "transmission.sweep", "params": big}) +
                 encode({"jsonrpc": "2.0", "id": 21, "method": "hello"}) +
                 encode({"jsonrpc": "2.0", "method": "$/cancel", "params": {"id": 21}}) +
                 encode({"jsonrpc": "2.0", "method": "$/cancel", "params": {"id": 20}}))
core.stdin.flush()
replies = {}
while len(replies) < 2:
    message, _, _ = read_frame(core.stdout)
    if "id" in message:
        replies[message["id"]] = message
check(replies[21].get("error", {}).get("code") == -32001, "a queued request cancelled before it starts gives -32001")
check(replies[20].get("error", {}).get("code") == -32001 or "result" in replies[20],
      "a running sweep either stops with -32001 or had already finished")

# ---- shutdown --------------------------------------------------------------------
core.stdin.close()
try:
    exit_code = core.wait(timeout=3)
except subprocess.TimeoutExpired:
    core.kill(); exit_code = None
check(exit_code == 0, "core exits 0 when stdin closes")

oversized = start()
oversized.stdin.write(struct.pack("<II", 0xFFFFFFF8, 0)); oversized.stdin.flush()
try:
    exit_code = oversized.wait(timeout=3)
except subprocess.TimeoutExpired:
    oversized.kill(); exit_code = None
check(exit_code == 2, "a frame above 1 GiB is a protocol error (exit 2)")
check("exceeds maximum" in oversized.stderr.read().decode(), "the protocol error message says what was expected and received")

print(f"\n{len(failures)} failure(s)")
sys.exit(1 if failures else 0)