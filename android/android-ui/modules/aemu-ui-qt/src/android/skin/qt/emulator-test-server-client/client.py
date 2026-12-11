#!/usr/bin/env python3
"""Standard-library SDK/CLI for AEMU Test Server protocol v1 (Python 3.9+)."""

import argparse
import copy
import ipaddress
import json
import math
import os
from pathlib import Path
import re
import socket
import struct
import sys
import threading
import time
import uuid


PACKAGE_DIR = Path(__file__).resolve().parent
EXIT_CODES = {
    "validation": 2, "transport": 3, "protocol": 3, "server": 4,
    "precondition": 5, "action_failed": 6, "wait_timeout": 7, "contract": 8,
    "interrupted": 130,
}


class ClientError(Exception):
    """Structured SDK failure; details are also returned by the CLI."""

    def __init__(self, kind, message, **details):
        super().__init__(message)
        self.kind = kind
        self.details = details

    def as_json(self):
        error = {"kind": self.kind, "message": str(self)}
        error.update(self.details)
        return {"ok": False, "error": error}


def reject_constant(value):
    raise ClientError("validation", "Non-finite JSON number: " + value)


def finite_float(value):
    result = float(value)
    if not math.isfinite(result):
        reject_constant(value)
    return result


def load_json(text):
    try:
        return json.loads(text, parse_constant=reject_constant, parse_float=finite_float)
    except (ValueError, UnicodeError) as exc:
        raise ClientError("validation", "Invalid JSON: " + str(exc)) from exc


def read_json_argument(value):
    if value == "-":
        return load_json(sys.stdin.read())
    if value.startswith("@"):
        return load_json(Path(value[1:]).read_text(encoding="utf-8-sig"))
    return load_json(value)


def is_number(value):
    return (isinstance(value, (int, float)) and not isinstance(value, bool)
            and (not isinstance(value, float) or math.isfinite(value)))


def same_value(left, right):
    if isinstance(left, bool) != isinstance(right, bool):
        return False
    return left == right


class Contract:
    """Validator for the JSON Schema subset used by the bundled contract."""

    KEYWORDS = {
        "$schema", "$defs", "$ref", "title", "description", "default",
        "type", "const", "enum", "required", "properties",
        "additionalProperties", "oneOf", "minimum", "maximum",
        "minLength", "maxLength", "minItems", "maxItems", "items",
    }

    def __init__(self):
        self.schema = load_json(
            (PACKAGE_DIR / "protocol.schema.json").read_text(encoding="utf-8"))
        self.transport = self.schema["x-transport"]
        self.operations = self.schema["x-operations"]

    def resolve(self, reference):
        if not reference.startswith("#/"):
            raise ClientError("validation", "Only local schema references are supported")
        node = self.schema
        for part in reference[2:].split("/"):
            node = node[part.replace("~1", "/").replace("~0", "~")]
        return node

    def validate(self, value, schema, path="$"):
        if schema is True:
            return
        if schema is False:
            raise ClientError("validation", path + " is not allowed")
        unknown = set(schema) - self.KEYWORDS
        if any(not key.startswith("x-") for key in unknown):
            raise ClientError("validation", "Unsupported schema keyword",
                              keywords=sorted(unknown))
        if "$ref" in schema:
            self.validate(value, self.resolve(schema["$ref"]), path)
        kind = schema.get("type")
        valid_types = {
            "object": isinstance(value, dict), "array": isinstance(value, list),
            "string": isinstance(value, str), "boolean": isinstance(value, bool),
            "number": is_number(value),
            "integer": is_number(value) and value == math.floor(value),
        }
        if kind is not None and not valid_types.get(kind, False):
            raise ClientError("validation", path + " must be " + kind)
        if "const" in schema and not same_value(value, schema["const"]):
            raise ClientError("validation", path + " has an unexpected value")
        if "enum" in schema and not any(same_value(value, item) for item in schema["enum"]):
            raise ClientError("validation", path + " must be one of " + str(schema["enum"]))
        for key, compare in (("minimum", "min"), ("maximum", "max")):
            if key in schema and is_number(value):
                invalid = value < schema[key] if compare == "min" else value > schema[key]
                if invalid:
                    raise ClientError("validation", path + " violates " + key)
        if isinstance(value, (str, list)):
            keys = ("minLength", "maxLength") if isinstance(value, str) else ("minItems", "maxItems")
            if len(value) < schema.get(keys[0], 0) or len(value) > schema.get(keys[1], math.inf):
                raise ClientError("validation", path + " has invalid length")
        if isinstance(value, dict):
            missing = set(schema.get("required", [])) - set(value)
            if missing:
                raise ClientError("validation", path + " missing " + ", ".join(sorted(missing)))
            properties = schema.get("properties", {})
            for key, item in value.items():
                if not isinstance(key, str):
                    raise ClientError("validation", path + " keys must be strings")
                if key in properties:
                    self.validate(item, properties[key], path + "." + key)
                elif schema.get("additionalProperties") is False:
                    raise ClientError("validation", path + " unexpected field " + key)
        if isinstance(value, list) and "items" in schema:
            for index, item in enumerate(value):
                self.validate(item, schema["items"], "%s[%d]" % (path, index))
        if "oneOf" in schema:
            matches = 0
            errors = []
            for option in schema["oneOf"]:
                try:
                    self.validate(value, option, path)
                    matches += 1
                except ClientError as exc:
                    errors.append(str(exc))
            if matches != 1:
                raise ClientError("validation", path + " must match exactly one request shape",
                                  alternatives=errors)

    def canonicalize(self, request):
        if not isinstance(request, dict):
            raise ClientError("validation", "Request must be an object")
        result = copy.deepcopy(request)
        # action is also a run_probe parameter; consume it only as an op alias.
        if not result.get("op") and "action" in result:
            result["op"] = result.pop("action")
        operation = result.get("op")
        if not isinstance(operation, str):
            raise ClientError("validation", "op must be a string")
        operation = self.schema["x-operationAliases"].get(operation, operation)
        result["op"] = operation
        self.rename_field(result, "objectName", "target")
        if operation == "set_checked":
            self.rename_field(result, "value", "checked")
        if operation == "set_combo":
            self.rename_field(result, "value", "index")
        result.setdefault("version", self.transport["protocolVersion"])
        result.setdefault("requestId", uuid.uuid4().hex)
        if operation not in self.operations:
            raise ClientError("validation", "Unknown operation: " + operation)
        # Select a branch for precise diagnostics, then validate the full union.
        for option in self.schema["$defs"]["request"]["oneOf"]:
            branch = self.resolve(option["$ref"])
            if branch["properties"]["op"]["const"] == operation:
                self.validate(result, branch)
                break
        self.validate(result, self.schema["$defs"]["request"])
        if operation == "invoke_cmd" and result["cmd"] == "TOOL_SCREENSHOT":
            extra = result.get("extra", "")
            file_path = extra.get("filePath", "") if isinstance(extra, dict) else extra
            # 接受服务端操作系统的路径，不能按客户端操作系统解析绝对路径。
            if (file_path != "" and
                    (not file_path.strip() or "\0" in file_path or
                     not file_path.endswith(".png"))):
                raise ClientError(
                    "validation", "TOOL_SCREENSHOT extra must be a PNG file path")
        if operation == "invoke_cmd" and result["cmd"] == "TOOL_RECORD_SCREEN":
            extra = result.get("extra", "")
            path = extra.get("filePath", "") if isinstance(extra, dict) else extra
            if (path != "" and
                    (not path.strip() or "\0" in path or not path.endswith(".mp4"))):
                raise ClientError("validation",
                                  "TOOL_RECORD_SCREEN extra must be an MP4 file path")
        self.validate_hand_authoring(result)
        if operation == "move_hmd" and not any(
                key in result for key in ("translationMeters", "rotationDegrees")):
            raise ClientError("validation", "move_hmd requires translationMeters or rotationDegrees")
        if operation == "set_hmd_pose":
            values = result["rotation"]
            scale = max(abs(value) for value in values)
            norm_limit = self.schema["x-hmdAction"]["minQuaternionNormExclusive"]
            if scale == 0 or scale <= norm_limit / math.sqrt(
                    sum((value / scale) ** 2 for value in values)):
                raise ClientError("validation", "HMD rotation norm must exceed " + str(norm_limit))
        if operation == "inject_guest_drag":
            points = result["path"]
            rules = self.schema["$defs"]["dragRequest"]["properties"]["path"]
            if points[0]["atMs"] != rules["x-firstAtMs"]:
                raise ClientError("validation", "path must start at atMs=0")
            for previous, current in zip(points, points[1:]):
                if current["atMs"] <= previous["atMs"]:
                    raise ClientError("validation", "path atMs must increase strictly")
            if points[-1]["atMs"] < rules["x-minDurationMs"]:
                raise ClientError("validation", "drag duration is too short")
        if operation == "inject_hand_sequence":
            seen_hands = set()
            rules = self.schema["$defs"]["handTrack"]["properties"]["keyframes"]
            for track in result["tracks"]:
                if track["hand"] in seen_hands:
                    raise ClientError("validation", "hand sequence tracks must use unique hands")
                seen_hands.add(track["hand"])
                keyframes = track["keyframes"]
                custom_joints = any(key in keyframes[0] for key in ("joints", "poseId"))
                min_norm = self.schema["x-handJoints"]["minQuaternionNorm"]
                for frame in keyframes:
                    if any(key in frame for key in ("joints", "poseId")) != custom_joints:
                        raise ClientError(
                            "validation", "joints or poseId must be present on every "
                            "keyframe of a custom track")
                    for joint in frame.get("joints", []):
                        norm = math.sqrt(sum(v * v for v in joint["rotation"]))
                        if norm < min_norm:
                            raise ClientError(
                                "validation", "joint rotation norm must be "
                                "at least " + str(min_norm))
                if keyframes[0]["atMs"] != rules["x-firstAtMs"]:
                    raise ClientError("validation", "hand sequence must start at atMs=0")
                if keyframes[0].get("gesture") not in rules["x-firstGesture"]:
                    raise ClientError("validation", "hand sequence must start with open or pinch")
                if keyframes[-1].get("gesture") != rules["x-finalGesture"]:
                    raise ClientError("validation", "hand sequence must end with explicit release")
                for previous, current in zip(keyframes, keyframes[1:]):
                    if current["atMs"] <= previous["atMs"]:
                        raise ClientError(
                            "validation", "hand sequence atMs must increase strictly")
                if keyframes[-1]["atMs"] < rules["x-minDurationMs"]:
                    raise ClientError("validation", "hand sequence duration is too short")
        if operation == "inject_hand_trajectory":
            trajectory = result["trajectory"]
            trajectory_type = trajectory["type"]
            if trajectory_type in ("circle", "spiral"):
                metadata = self.schema["x-syntheticHandInput"]
                duration = int(trajectory.get(
                    "durationMs", metadata["trajectoryDefaultDurationMs"]))
                turns = trajectory.get("turns", 1)
                start_radius = trajectory.get("radius", trajectory.get("startRadius"))
                end_radius = trajectory.get("radius", trajectory.get("endRadius"))
                desired = max(
                    8, math.ceil(turns * metadata["curveSegmentsPerTurn"]))
                segments = min(
                    desired, metadata["sequenceMaxKeyframes"] - 1, duration)
                direction = 1 if trajectory.get("clockwise", True) else -1
                center = trajectory["center"]
                start_angle = trajectory.get("startAngleDegrees", 0)
                for index in range(segments + 1):
                    progress = index / segments
                    radius = start_radius + (end_radius - start_radius) * progress
                    angle = math.radians(
                        start_angle + direction * 360 * turns * progress)
                    x = center["x"] + radius * math.cos(angle)
                    y = center["y"] + radius * math.sin(angle)
                    if x < -1e-9 or x > 1 + 1e-9 or y < -1e-9 or y > 1 + 1e-9:
                        raise ClientError(
                            "validation", "generated trajectory leaves normalized viewport")
            if (trajectory_type == "push_pull"
                    and trajectory["nearDepthMeters"] >= trajectory["farDepthMeters"]):
                raise ClientError(
                    "validation", "nearDepthMeters must be less than farDepthMeters")
            if trajectory_type == "two_hand_scale":
                if trajectory["startSpan"] == trajectory["endSpan"]:
                    raise ClientError(
                        "validation", "startSpan and endSpan must differ")
                center = trajectory["center"]
                angle = math.radians(trajectory.get("angleDegrees", 0))
                for span in (trajectory["startSpan"], trajectory["endSpan"]):
                    dx = math.cos(angle) * span * 0.5
                    dy = math.sin(angle) * span * 0.5
                    if (center["x"] - abs(dx) < -1e-9
                            or center["x"] + abs(dx) > 1 + 1e-9
                            or center["y"] - abs(dy) < -1e-9
                            or center["y"] + abs(dy) > 1 + 1e-9):
                        raise ClientError(
                            "validation", "generated trajectory leaves normalized viewport")
        if "gaze" in result:
            gaze_frames = result["gaze"]["keyframes"]
            if operation == "inject_hand_sequence":
                duration = max(track["keyframes"][-1]["atMs"]
                               for track in result["tracks"])
            else:
                duration = result["trajectory"].get(
                    "durationMs",
                    self.schema["x-syntheticHandInput"]["trajectoryDefaultDurationMs"])
            if gaze_frames[0]["atMs"] != 0:
                raise ClientError("validation", "gaze must start at atMs=0")
            if gaze_frames[-1]["atMs"] > duration:
                raise ClientError("validation", "gaze extends beyond the hand sequence")
            for previous, current in zip(gaze_frames, gaze_frames[1:]):
                if current["atMs"] <= previous["atMs"]:
                    raise ClientError("validation", "gaze atMs must increase strictly")
        if "gazeFollow" in result:
            if "gaze" in result:
                raise ClientError(
                    "validation", "gaze and gazeFollow are mutually exclusive")
            if operation == "inject_hand_sequence" and len(result["tracks"]) != 1:
                raise ClientError(
                    "validation", "gazeFollow requires exactly one hand track")
            if (operation == "inject_hand_trajectory"
                    and result["trajectory"]["type"] == "two_hand_scale"):
                raise ClientError(
                    "validation", "gazeFollow does not support two_hand_scale")
        try:
            payload = json.dumps(result, ensure_ascii=False, allow_nan=False,
                                 separators=(",", ":")).encode("utf-8")
        except (TypeError, ValueError, UnicodeError) as exc:
            raise ClientError("validation", "Request is not UTF-8 JSON") from exc
        if len(payload) > self.transport["maxRequestBytes"]:
            raise ClientError("validation", "Request exceeds byte limit")
        return result

    def validate_hand_authoring(self, request):
        operation = request["op"]
        if "hand" not in operation:
            return
        poses = list(request.get("hands", [])) + list(request.get("poses", []))
        poses.append(request)
        tracks = request.get("tracks", [])
        if tracks:
            hands = [track["hand"] for track in tracks]
            if len(set(hands)) != len(hands):
                raise ClientError("validation", "tracks must use unique hands")
        if request.get("hands") and {pose["hand"] for pose in request["hands"]} != {"left", "right"}:
            raise ClientError("validation", "hands requires exactly left and right")
        for track in tracks:
            frames = track["keyframes"]
            poses.extend(frames)
            custom = ["joints" in frame or "poseId" in frame for frame in frames]
            if any(custom) and not all(custom):
                raise ClientError("validation", "custom tracks require joints or poseId on every frame")
            if "skeletonConstraint" in track and not all(custom):
                raise ClientError("validation", "skeletonConstraint requires custom joints")
            pivots = [frame.get("rootTransform", {}).get("pivotJoint", "wrist") for frame in frames]
            if len({1 if pivot == "wrist" else pivot for pivot in pivots}) > 1:
                raise ClientError("validation", "pivotJoint must remain constant within a track")
            for previous, current in zip(frames, frames[1:]):
                if current["atMs"] <= previous["atMs"]:
                    raise ClientError("validation", "keyframe atMs must increase strictly")
        for pose in poses:
            # In put, poseId names the destination; elsewhere it is a source.
            if operation != "hand_pose/put" and "joints" in pose and "poseId" in pose:
                raise ClientError("validation", "provide joints or poseId, not both")
            if "rootTransform" in pose and not any(key in pose for key in ("joints", "poseId")):
                raise ClientError("validation", "rootTransform requires joints or poseId")
            rotations = [joint["rotation"] for joint in pose.get("joints", []) if "rotation" in joint]
            if "rotation" in pose.get("rootTransform", {}):
                rotations.append(pose["rootTransform"]["rotation"])
            for rotation in rotations:
                if math.sqrt(sum(value * value for value in rotation)) < 1e-6:
                    raise ClientError("validation", "rotation quaternion must have a nonzero norm")
        if "context" in request:
            rotation = request["context"]["hmdOrientation"]
            if math.sqrt(sum(value * value for value in rotation)) < 1e-6:
                raise ClientError("validation", "context orientation must have a nonzero norm")
        if operation == "get_hand_action" and request.get("maxDetails", 0) and not request.get("diagnostics"):
            raise ClientError("validation", "maxDetails requires diagnostics=true")
        if operation == "hand_timeline/commit":
            if "context" in request and not request.get("dryRun") and "checks" not in request:
                raise ClientError("validation", "context requires dryRun or checks")
            checks = request.get("checks", {})
            if checks.get("minKeyframeIntervalMs", 33) > checks.get("maxKeyframeIntervalMs", 500):
                raise ClientError("validation", "minimum keyframe interval exceeds maximum")

    @staticmethod
    def rename_field(request, old, new):
        if old not in request:
            return
        if new in request:
            raise ClientError("validation", "Use only one of " + old + " and " + new)
        request[new] = request.pop(old)

    def read_only(self, request):
        if (request["op"] == "invoke_cmd" and
                request["cmd"] == "TOOL_GET_RECORDING_STATE"):
            return True
        if request["op"] == "hand_timeline/commit" and request.get("dryRun") is True:
            return True
        if request["op"] == "run_probe":
            return self.schema["x-probes"][request["capability"]][request["action"]]["readOnly"]
        return self.operations[request["op"]]["readOnly"]

    def hand_capabilities(self, request):
        required = set()
        if "hand" not in request["op"]:
            return required
        objects = [request]
        while objects:
            item = objects.pop()
            for key, value in item.items():
                if isinstance(value, dict):
                    objects.append(value)
                elif isinstance(value, list):
                    objects.extend(child for child in value if isinstance(child, dict))
                capability = {
                    "rootTransform": "hand_root_transform_v1",
                    "playbackRate": "hand_playback_rate_v1",
                    "poseId": "hand_pose_reference_v1",
                    "skeletonConstraint": "hand_skeleton_constraint_v1",
                    "hands": "hand_bimanual_pose_v1",
                    "checks": "hand_plan_checks_v1",
                }.get(key)
                if capability:
                    required.add(capability)
        if request.get("recordDiagnostics") or request.get("diagnostics"):
            required.add("hand_send_diagnostics_v1")
        if request.get("dryRun"):
            required.update(("hand_plan_checks_v1", "hand_pose_preview_v1"))
        if request["op"] == "project_hand_pose" and any(
                key in request for key in ("poseId", "rootTransform", "extraPoints",
                                          "context", "poses", "timelineId")):
            required.add("hand_pose_preview_v1")
        return required


def positive_seconds(value, name):
    if not is_number(value) or value <= 0:
        raise ClientError("validation", name + " must be finite and positive")
    try:
        return float(value)
    except OverflowError as exc:
        raise ClientError("validation", name + " is too large") from exc


def remaining(deadline):
    seconds = deadline - time.monotonic()
    if seconds <= 0:
        raise socket.timeout("request deadline exceeded")
    return seconds


def recv_exact(connection, count, deadline):
    result = bytearray()
    while len(result) < count:
        connection.settimeout(remaining(deadline))
        chunk = connection.recv(count - len(result))
        if not chunk:
            raise OSError("connection closed before the complete response")
        result.extend(chunk)
    return bytes(result)


class Client:
    """One connection per request, serialized per instance, with no retries."""

    def __init__(self, host="127.0.0.1", port=None, timeout=5.0):
        self.contract = Contract()
        self.host = "127.0.0.1" if host == "localhost" else host
        if not isinstance(self.host, str):
            raise ClientError("validation", "host must be an IPv4 literal or localhost")
        try:
            ipaddress.IPv4Address(self.host)
        except (ValueError, TypeError) as exc:
            raise ClientError("validation", "host must be an IPv4 literal or localhost") from exc
        if port is None:
            port = os.environ.get("AEMU_TEST_SERVER_PORT",
                                  self.contract.transport["defaultPort"])
        try:
            self.port = int(port)
        except (ValueError, TypeError) as exc:
            raise ClientError("validation", "port must be an integer") from exc
        if isinstance(port, (bool, float)) or not 1 <= self.port <= 65535:
            raise ClientError("validation", "port must be within [1,65535]")
        self.timeout = positive_seconds(timeout, "timeout")
        self._lock = threading.RLock()

    def _exchange(self, request, timeout=None):
        seconds = self.timeout if timeout is None else positive_seconds(timeout, "timeout")
        deadline = time.monotonic() + seconds
        payload = json.dumps(request, ensure_ascii=False, allow_nan=False,
                             separators=(",", ":")).encode("utf-8")
        frame = struct.pack(">II", self.contract.transport["requestCommand"], len(payload)) + payload
        send_started = False
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as connection:
                connection.settimeout(remaining(deadline))
                connection.connect((self.host, self.port))
                connection.settimeout(remaining(deadline))
                send_started = True
                connection.sendall(frame)
                length = struct.unpack(">I", recv_exact(connection, 4, deadline))[0]
                if not 0 < length <= self.contract.transport["clientMaxResponseBytes"]:
                    raise ClientError("protocol", "Response length exceeds client limit or is zero")
                body = recv_exact(connection, length, deadline)
            try:
                response = load_json(body.decode("utf-8"))
                self.contract.validate(response, self.contract.schema["$defs"]["response"])
            except (ClientError, UnicodeError) as exc:
                raise ClientError("protocol", "Invalid response: " + str(exc)) from exc
            if response.get("requestId") != request["requestId"]:
                raise ClientError("protocol", "Response requestId mismatch")
            if response["ok"] and response["data"] != response["result"]:
                raise ClientError("protocol", "Response data/result mismatch")
            if not response["ok"]:
                raise ClientError("server", response["error"], response=response)
            return response
        except KeyboardInterrupt as exc:
            raise ClientError(
                "interrupted", "Interrupted; a submitted action is not cancelled",
                requestId=request["requestId"], op=request["op"],
                outcomeUnknown=send_started and not self.contract.read_only(request),
            ) from exc
        except OSError as exc:
            raise ClientError(
                "transport", str(exc), requestId=request["requestId"], op=request["op"],
                outcomeUnknown=send_started and not self.contract.read_only(request),
            ) from exc
        except ClientError as exc:
            exc.details.setdefault("requestId", request["requestId"])
            exc.details.setdefault("op", request["op"])
            if exc.kind == "protocol":
                exc.details["outcomeUnknown"] = send_started and not self.contract.read_only(request)
            raise

    def _preflight(self, request, timeout=None):
        if (request["op"] == "invoke_cmd" and
                request["cmd"] == "TOOL_GET_RECORDING_STATE"):
            return
        metadata = self.contract.operations[request["op"]]
        needs_ui = metadata["uiControl"] and not (
            request["op"] == "hand_timeline/commit" and request.get("dryRun") is True)
        capability = request.get("capability", metadata.get("capability"))
        hand_capabilities = self.contract.hand_capabilities(request)
        if not needs_ui and not capability and not hand_capabilities:
            return
        state_request = self.contract.canonicalize({"op": "get_state"})
        state = self._exchange(state_request, timeout)["data"]
        if (needs_ui and
                state.get("uiControlEnabled") is not True):
            raise ClientError("precondition", "UI control disabled; check server launch configuration")
        required_capabilities = [capability] if capability else []
        required_capabilities.extend(sorted(hand_capabilities))
        if "gaze" in request or "gazeFollow" in request:
            required_capabilities.append(
                self.contract.schema["x-gazeInput"]["capability"])
        if request["op"] == "inject_hand_sequence" and any(
                any(key in frame for key in ("joints", "poseId")) for track in request["tracks"]
                for frame in track["keyframes"]):
            required_capabilities.append(
                self.contract.schema["x-handJoints"]["capability"])
        for capability in required_capabilities:
            capabilities = state.get("capabilities", {})
            if not isinstance(capabilities, dict) or not same_value(capabilities.get("schemaVersion"), 1):
                raise ClientError("precondition", "Missing or unsupported capability manifest")
            descriptor = capabilities.get(capability, {})
            if (not isinstance(descriptor, dict) or descriptor.get("supported") is not True
                    or not same_value(descriptor.get("version"), 1)):
                raise ClientError("precondition", "Required capability unavailable",
                                  capability=capability, descriptor=descriptor)

    def request(self, request):
        """Return a wire envelope; reject locally invalid/unsupported requests."""
        canonical = self.contract.canonicalize(request)
        with self._lock:
            self._preflight(canonical)
            return self._exchange(canonical)

    def get_state(self):
        return self.request({"op": "get_state"})

    def hand_catalog(self):
        return self.request({"op": "get_hand_catalog"})

    def get_scene(self):
        return self.request({"op": "get_scene"})

    def set_scene(self, scene, image_path=None):
        request = {"op": "set_scene", "scene": scene}
        if image_path is not None:
            request["imagePath"] = image_path
        return self.request(request)

    def set_custom_scene(self, image_path):
        return self.set_scene("custom", image_path)

    def get_graphics_level(self):
        return self.request({"op": "get_graphics_level"})

    def capture_screenshot(self, file_path=None, force_16_by_9=None):
        request = {"op": "invoke_cmd", "cmd": "TOOL_SCREENSHOT"}
        if force_16_by_9 is not None:
            request["extra"] = {"force16By9": force_16_by_9}
            if file_path is not None:
                request["extra"]["filePath"] = file_path
        elif file_path is not None:
            request["extra"] = file_path
        return self.request(request)

    def start_recording(self, file_path=None, force_16_by_9=None,
                        capture_cursor=None):
        request = {"op": "invoke_cmd", "cmd": "TOOL_RECORD_SCREEN"}
        options = {}
        if force_16_by_9 is not None:
            options["force16By9"] = force_16_by_9
        if capture_cursor is not None:
            options["captureCursor"] = capture_cursor
        if options:
            if file_path is not None:
                options["filePath"] = file_path
            request["extra"] = options
        elif file_path is not None:
            request["extra"] = file_path
        return self._recording_request(request, True)

    def stop_recording(self):
        return self._recording_request(
            {"op": "invoke_cmd", "cmd": "TOOL_STOP_RECORD"}, False)

    def get_recording_state(self):
        response = self.request({"op": "invoke_cmd", "cmd": "TOOL_GET_RECORDING_STATE"})
        data = response["data"]
        states = ("Idle", "Starting", "Recording", "Stopping")
        if (data.get("cmd") != "TOOL_GET_RECORDING_STATE" or
                data.get("accepted") is not True or data.get("state") not in states or
                not isinstance(data.get("filePath"), str) or
                data.get("recording") is not (data.get("state") != "Idle") or
                (data["state"] != "Idle" and
                 (data.get("source") not in ("Ui", "Command") or not data["filePath"])) or
                (data["state"] == "Idle" and data.get("source") != "")):
            raise ClientError("protocol", "Incomplete recording state",
                              requestId=response["requestId"])
        return response

    def _recording_request(self, request, recording):
        response = self.request(request)
        data = response["data"]
        if (not isinstance(data, dict) or data.get("accepted") is not True or
                data.get("cmd") != request["cmd"] or
                data.get("recording") is not recording or
                data.get("format") != "mp4" or
                not isinstance(data.get("filePath"), str) or
                not data["filePath"].endswith(".mp4")):
            raise ClientError("protocol", "Incomplete recording result",
                              requestId=response["requestId"], outcomeUnknown=True)
        return response

    def set_graphics_level(self, level):
        return self.request(
            {"op": "set_graphics_level", "level": level})

    def set_hand_gesture(self, hand, gesture, x=None, y=None,
                         depth_meters=None, lease_ms=None):
        request = {"op": "set_hand_gesture", "hand": hand,
                   "gesture": gesture}
        optional = {
            "x": x, "y": y, "depthMeters": depth_meters, "leaseMs": lease_ms,
        }
        for key, value in optional.items():
            if value is not None:
                request[key] = value
        return self.request(request)

    def set_synthetic_hand_frame(self, hand, joints=None, gesture="pinch",
                                 x=None, y=None, depth_meters=None,
                                 lease_ms=None, pose_id=None, root_transform=None):
        # Immediately applies one hand frame and keeps re-sending it on the
        # host frame timer for lease_ms. Supply either inline 26-joint
        # OpenXR-order `joints` or a `pose_id` previously stored via
        # hand_pose_put. A same-hand call replaces the held frame; let the
        # lease expire or use set_hand_gesture(..., gesture="release") to clear.
        request = {"op": "set_synthetic_hand_frame", "hand": hand,
                   "gesture": gesture}
        if pose_id is not None:
            request["poseId"] = pose_id
        if joints is not None:
            request["joints"] = joints
        optional = {
            "x": x, "y": y, "depthMeters": depth_meters, "leaseMs": lease_ms,
            "rootTransform": root_transform,
        }
        for key, value in optional.items():
            if value is not None:
                request[key] = value
        return self.request(request)

    def set_synthetic_hand_frames(self, hands, lease_ms=2000, record_diagnostics=False):
        return self.request({"op": "set_synthetic_hand_frame", "hands": hands,
                             "leaseMs": lease_ms, "recordDiagnostics": record_diagnostics})

    def project_hand_pose(self, **parameters):
        return self.request(dict(parameters, op="project_hand_pose"))

    def stop_hand_action(self, action_id):
        return self.request({"op": "stop_hand_action", "actionId": action_id})

    def get_hmd_pose(self):
        return self.request({"op": "get_hmd_pose"})

    def get_hand_model_visibility(self):
        return self.request({"op": "get_hand_model_visibility"})

    def set_hand_model_visibility(self, mode):
        return self.request({"op": "set_hand_model_visibility", "mode": mode})

    def set_hmd_pose(self, position_meters, rotation):
        return self.request({"op": "set_hmd_pose", "positionMeters": position_meters,
                             "rotation": rotation})

    def get_hmd_action(self, action_id=None):
        request = {"op": "get_hmd_action"}
        if action_id is not None:
            request["actionId"] = action_id
        return self.request(request)

    def stop_hmd_action(self, action_id):
        return self.request({"op": "stop_hmd_action", "actionId": action_id})

    def move_hmd(self, translation_meters=None, rotation_degrees=None,
                 space="local", duration_ms=400, easing="smoothstep",
                 wait=False, wait_timeout=35.0):
        request = {"op": "move_hmd", "space": space,
                   "durationMs": duration_ms, "easing": easing}
        if translation_meters is not None:
            request["translationMeters"] = translation_meters
        if rotation_degrees is not None:
            request["rotationDegrees"] = rotation_degrees
        return self._submit_action(
            request, wait, wait_timeout, self.wait_hmd_action, "HMD action")

    def wait_hmd_action(self, action_id, timeout=35.0, poll_interval=0.05):
        """Wait for completed/stopped, without resubmitting or cancelling."""
        return self._wait_action(action_id, timeout, poll_interval,
                                 "get_hmd_action", "x-hmdAction", "HMD")

    def get_hand_action(self, action_id=None, diagnostics=False, max_details=0):
        request = {"op": "get_hand_action", "diagnostics": diagnostics,
                   "maxDetails": max_details}
        if action_id is not None:
            request["actionId"] = action_id
        return self.request(request)

    # --- Named 26-joint pose registry (hand_pose/*) ------------------------
    def hand_pose_put(self, joints, pose_id=None, hand=None):
        request = {"op": "hand_pose/put", "joints": joints}
        if pose_id is not None:
            request["poseId"] = pose_id
        if hand is not None:
            request["hand"] = hand
        return self.request(request)

    def hand_pose_get(self, pose_id):
        return self.request({"op": "hand_pose/get", "poseId": pose_id})

    def hand_pose_list(self):
        return self.request({"op": "hand_pose/list"})

    def hand_pose_delete(self, pose_id):
        return self.request({"op": "hand_pose/delete", "poseId": pose_id})

    # --- Chunked long-timeline transport (hand_timeline/*) -----------------
    # The agent/kit owns beat-sheet authoring and splits per-hand keyframe
    # lists into <=64-keyframe, <=maxRequestBytes chunks; the server only
    # buffers and merges them, then plays one sequence action on commit.
    def hand_timeline_create(self, playback_rate=None):
        request = {"op": "hand_timeline/create"}
        if playback_rate is not None:
            request["playbackRate"] = playback_rate
        return self.request(request)

    def hand_timeline_append(self, timeline_id, tracks):
        return self.request({
            "op": "hand_timeline/append",
            "timelineId": timeline_id,
            "tracks": tracks,
        })

    def hand_timeline_commit(self, timeline_id, playback_rate=None, dry_run=False,
                             checks=None, context=None, record_diagnostics=False):
        request = {"op": "hand_timeline/commit", "timelineId": timeline_id}
        request.update(dryRun=dry_run, recordDiagnostics=record_diagnostics)
        if checks is not None:
            request["checks"] = checks
        if context is not None:
            request["context"] = context
        if playback_rate is not None:
            request["playbackRate"] = playback_rate
        return self.request(request)

    def hand_timeline_discard(self, timeline_id):
        return self.request({
            "op": "hand_timeline/discard",
            "timelineId": timeline_id,
        })

    def set_gaze(self, x, y, depth_meters=2.0, lease_ms=2000):
        return self.request({
            "op": "set_gaze", "x": x, "y": y,
            "depthMeters": depth_meters, "leaseMs": lease_ms,
        })

    def release_gaze(self):
        return self.request({"op": "release_gaze"})

    def hand_sequence(self, tracks, wait=False, wait_timeout=40.0, gaze=None,
                      gaze_follow=None, playback_rate=None, record_diagnostics=None):
        request = {"op": "inject_hand_sequence", "tracks": tracks}
        if gaze is not None:
            request["gaze"] = gaze
        if gaze_follow is not None:
            request["gazeFollow"] = gaze_follow
        if playback_rate is not None:
            request["playbackRate"] = playback_rate
        if record_diagnostics is not None:
            request["recordDiagnostics"] = record_diagnostics
        return self._submit_action(
            request, wait, wait_timeout, self.wait_hand_action, "hand action")

    def hand_trajectory(self, trajectory, wait=False, wait_timeout=40.0,
                        gaze=None, gaze_follow=None, record_diagnostics=None):
        request = {"op": "inject_hand_trajectory", "trajectory": trajectory}
        if gaze is not None:
            request["gaze"] = gaze
        if gaze_follow is not None:
            request["gazeFollow"] = gaze_follow
        if record_diagnostics is not None:
            request["recordDiagnostics"] = record_diagnostics
        return self._submit_action(
            request, wait, wait_timeout, self.wait_hand_action, "hand action")

    def run_hand_action(self, action, mode_policy=None, wait=False,
                        wait_timeout=40.0, record_diagnostics=None):
        request = {"op": "run_hand_action", "action": action}
        if mode_policy is not None:
            request["modePolicy"] = mode_policy
        if record_diagnostics is not None:
            request["recordDiagnostics"] = record_diagnostics
        return self._submit_action(
            request, wait, wait_timeout, self.wait_hand_action, "hand action")

    def set_mode(self, mode):
        return self.request({"op": "set_interaction_mode", "mode": mode})

    def tap(self, source, hand, x, y, hold_ms=80, wait=False, wait_timeout=20.0):
        request = {"op": "inject_guest_tap", "source": source, "hand": hand,
                   "x": x, "y": y, "holdMs": hold_ms}
        return self._submit_action(
            request, wait, wait_timeout, self.wait_action, "input")

    def drag(self, source, hand, path, hold_before_ms=80, hold_after_ms=80,
             wait=False, wait_timeout=20.0):
        request = {"op": "inject_guest_drag", "source": source, "hand": hand,
                   "path": path, "holdBeforeMoveMs": hold_before_ms,
                   "holdAfterMoveMs": hold_after_ms}
        return self._submit_action(
            request, wait, wait_timeout, self.wait_action, "input")

    def _submit_action(self, request, wait, wait_timeout, waiter, label):
        positive_seconds(wait_timeout, "wait_timeout")
        with self._lock:
            response = self.request(request)
            if not wait:
                return response
            action_id = response["data"].get("actionId")
            try:
                self.contract.validate(action_id, self.contract.schema["$defs"]["actionId"])
            except ClientError as exc:
                raise ClientError("protocol", "Accepted " + label + " has no valid actionId",
                                  response=response, outcomeUnknown=True) from exc
            try:
                return waiter(action_id, wait_timeout)
            except ClientError as exc:
                exc.details.setdefault("actionId", action_id)
                exc.details["acceptedRequestId"] = response["requestId"]
                raise

    def wait_action(self, action_id, timeout=20.0, poll_interval=0.05):
        """Wait for an existing action. Never submits, retries or cancels input."""
        return self._wait_action(
            action_id, timeout, poll_interval, "get_input_action",
            "x-inputAction", "Input")

    def wait_hand_action(self, action_id, timeout=40.0,
                         poll_interval=0.05):
        """Wait for an existing hand sequence without submitting or cancelling."""
        return self._wait_action(
            action_id, timeout, poll_interval, "get_hand_action",
            "x-handAction", "Hand")

    def _wait_action(self, action_id, timeout, poll_interval, query_op,
                     metadata_key, label):
        timeout = positive_seconds(timeout, "wait timeout")
        poll_interval = positive_seconds(poll_interval, "poll interval")
        template = self.contract.canonicalize(
            {"op": query_op, "actionId": action_id})
        with self._lock:
            deadline = time.monotonic() + timeout
            last_response = None
            try:
                self._preflight(template, min(self.timeout, remaining(deadline)))
                while True:
                    query = dict(template, requestId=uuid.uuid4().hex)
                    response = self._exchange(query, min(self.timeout, remaining(deadline)))
                    last_response = response
                    data = response["data"]
                    if not same_value(data.get("actionId"), action_id):
                        raise ClientError(
                            "protocol", label + " actionId mismatch",
                            response=response)
                    metadata = self.contract.schema[metadata_key]
                    state = data.get(metadata.get("stateField", "state"))
                    if state in metadata.get("successStates", ["completed"]):
                        return response
                    if state == "failed":
                        raise ClientError(
                            "action_failed",
                            data.get("error", "Host " + label.lower() +
                                     " action failed"),
                            response=response)
                    if state not in self.contract.schema[metadata_key]["activeStates"]:
                        raise ClientError(
                            "protocol", "Unexpected " + label.lower() +
                            " action state", response=response)
                    time.sleep(min(poll_interval, remaining(deadline)))
            except KeyboardInterrupt as exc:
                raise ClientError("interrupted", "Interrupted; input is not cancelled",
                                  actionId=action_id, outcomeUnknown=True) from exc
            except (socket.timeout, ClientError) as exc:
                if isinstance(exc, socket.timeout) or (
                        isinstance(exc, ClientError) and exc.kind == "transport"
                        and time.monotonic() >= deadline):
                    raise ClientError("wait_timeout", "Action wait deadline exceeded; input not cancelled",
                                      actionId=action_id, lastResponse=last_response,
                                      outcomeUnknown=True) from exc
                exc.details.setdefault("actionId", action_id)
                exc.details["outcomeUnknown"] = exc.kind != "action_failed"
                raise


def check_contract(source_dir=None):
    contract = Contract()
    source = Path(source_dir) if source_dir else PACKAGE_DIR.parent
    try:
        server = (source / "emulator-test-server.cpp").read_text(encoding="utf-8")
        hand_handler = re.search(
            r'#include "android/skin/qt/((?:hand-input/)?'
            r'(?:hand-request-handler|emulator-test-server-hand))\.h"', server)
        if hand_handler:
            # The split is one source contract: require every component instead
            # of silently checking an incomplete set of implementation files.
            hand_source = source / Path(hand_handler.group(1)).parent
            components = (
                source / (hand_handler.group(1) + ".cpp"),
                source / "emulator-test-server-utils.cpp",
                source / "emulator-test-server-utils.h",
                hand_source / "synthetic-hand-input.cpp",
                hand_source / "synthetic-hand-pose.cpp",
                hand_source / "synthetic-hand-actions.cpp",
                hand_source / "synthetic-hand-constants.h",
            )
            server += "\n" + "\n".join(
                path.read_text(encoding="utf-8") for path in components)
        scene_manager = (source / "scene-data-manager.cpp").read_text(encoding="utf-8")
        protocol = (source / "emulator-test-server-protocol.cpp").read_text(encoding="utf-8")
        header = (source / "emulator-test-server-protocol.h").read_text(encoding="utf-8")
    except OSError as exc:
        raise ClientError("contract", "Source unavailable; pass --source-dir containing server files",
                          sourceDir=str(source)) from exc
    mismatches = []
    operations = set(re.findall(r'operation == "([^"]+)"', server))
    expected = set(contract.operations) | set(contract.schema["x-operationAliases"])
    if operations != expected:
        mismatches.append({"operations": {"source": sorted(operations), "contract": sorted(expected)}})
    capabilities = {}
    for name, value in re.findall(
            r'capabilities\.insert\(\s*"([^"]+)"\s*,\s*capabilityDescriptor\(\s*(\w+)', protocol):
        capabilities[name] = {"true": True, "false": False}.get(value, "dynamic")
    if capabilities != contract.schema["x-capabilities"]:
        mismatches.append({"capabilities": {"source": capabilities, "contract": contract.schema["x-capabilities"]}})
    authoring_bindings = {
        "timelineMaxSessions": "kHandTimelineMaxSessions",
        "timelineCacheMaxKeyframes": "kHandTimelineCacheMaxKeyframes",
        "timelineMaxKeyframesPerHand": "kHandTimelineMaxKeyframesPerHand",
        "timelineMaxTotalKeyframes": "kHandTimelineMaxTotalKeyframes",
        "timelineAppendMaxKeyframesPerHand": "kHandTimelineAppendMaxKeyframes",
        "timelineIdleTtlMs": "kHandTimelineIdleTtlMs",
        "poseMaxEntries": "kHandPoseMaxEntries",
        "poseIdleTtlMs": "kHandPoseIdleTtlMs",
        "purgeIntervalMs": "kHandAuthoringPurgeIntervalMs",
        "previewMaxSamples": "kHandPreviewMaxSamples",
        "previewMaxExtraPoints": "kHandPreviewMaxExtraPoints",
        "previewMaxResponseBytes": "kHandPreviewMaxResponseBytes",
        "checkMaxSamples": "kHandCheckMaxSamples",
        "checkMaxIssues": "kHandCheckMaxIssues",
    }
    for key, constant in authoring_bindings.items():
        match = re.search(r"\b" + constant + r"\s*=\s*(\d+(?:\s*\*\s*\d+)*)\s*;", server)
        actual = math.prod(int(part.strip()) for part in match.group(1).split("*")) if match else None
        if actual != contract.schema["x-handAuthoring"][key]:
            mismatches.append({"handAuthoring": key, "source": actual})
        if not re.search(r'limits\.insert\("' + key + r'",\s*(?:int\()?'
                         + constant + r"\)?\);", server):
            mismatches.append({"handCatalogLimit": key})
    for reference, key in (
            ("#/$defs/projectHandPoseRequest/properties/sampleTimesMs/maxItems", "previewMaxSamples"),
            ("#/$defs/projectHandPoseRequest/properties/poses/maxItems", "previewMaxSamples"),
            ("#/$defs/handExtraPoints/maxItems", "previewMaxExtraPoints"),
            ("#/$defs/handTimelineChunkTrack/properties/keyframes/maxItems", "timelineAppendMaxKeyframesPerHand")):
        if contract.resolve(reference) != contract.schema["x-handAuthoring"][key]:
            mismatches.append({"handAuthoringSchema": reference})
    if (contract.resolve("#/$defs/handActionRequest/properties/maxDetails/maximum") !=
            contract.schema["x-handAction"]["diagnosticCapacity"]):
        mismatches.append({"diagnosticCapacity": "schema mismatch"})
    scene_names = re.search(r"kSceneNames\{(.*?)\};", scene_manager, re.DOTALL)
    source_scenes = re.findall(r'"([^"]+)"', scene_names.group(1)) if scene_names else []
    contract_scenes = contract.schema["$defs"]["scene"]["enum"]
    source_scenes.append("custom")
    if source_scenes != contract_scenes:
        mismatches.append({"scenes": {"source": source_scenes, "contract": contract_scenes}})
    synthetic_metadata = contract.schema["x-syntheticHandInput"]
    trajectory_start = server.find("bool buildHandTrajectory(")
    # The closing brace at column zero ends this function. A namespace may
    # also contain semantic action compilers with their own type strings.
    trajectory_end = server.find("\n}", trajectory_start)
    trajectory_source = (
        server[trajectory_start:trajectory_end]
        if trajectory_start >= 0 and trajectory_end > trajectory_start else "")
    source_presets = set(re.findall(
        r'type\s*[!=]=\s*"([^"]+)"', trajectory_source))
    contract_presets = set(synthetic_metadata["trajectoryPresets"])
    if source_presets != contract_presets:
        mismatches.append({
            "trajectoryPresets": {
                "source": sorted(source_presets),
                "contract": sorted(contract_presets),
            },
        })
    synthetic_integer_constants = {
        "frameIntervalMs": (server, "kSyntheticFrameIntervalMs"),
        "releaseFrames": (server, "kSyntheticReleaseFrames"),
        "defaultLeaseMs": (server, "kSyntheticHandDefaultLeaseMs"),
        "minLeaseMs": (server, "kSyntheticHandMinLeaseMs"),
        "maxLeaseMs": (server, "kSyntheticHandMaxLeaseMs"),
        "sequenceMinDurationMs": (
            server, "kSyntheticHandSequenceMinDurationMs"),
        "sequenceMaxDurationMs": (
            server, "kSyntheticHandSequenceMaxDurationMs"),
        "sequenceMaxKeyframes": (
            server, "kSyntheticHandSequenceMaxKeyframes"),
        "sequenceMaxTracks": (
            server, "kSyntheticHandSequenceMaxTracks"),
        "sequenceHistoryCapacity": (
            server, "kSyntheticSequenceHistoryCapacity"),
        "trajectoryDefaultDurationMs": (
            server, "kSyntheticHandTrajectoryDefaultDurationMs"),
        "curveSegmentsPerTurn": (
            server, "kSyntheticHandCurveSegmentsPerTurn"),
        "trajectoryMaxTurns": (
            server, "kSyntheticHandTrajectoryMaxTurns"),
        "pushPullMaxCycles": (
            server, "kSyntheticHandPushPullMaxCycles"),
    }
    for key, (source_text, constant) in synthetic_integer_constants.items():
        match = re.search(r"\b" + re.escape(constant) + r"\s*=\s*(\d+)\s*;",
                          source_text)
        actual = int(match.group(1)) if match else None
        if actual != synthetic_metadata[key]:
            mismatches.append({"syntheticHand": key, "source": actual,
                               "contract": synthetic_metadata[key]})
    synthetic_number_constants = {
        "defaultDepthMeters": "kSyntheticHandDefaultDepthMeters",
        "minDepthMeters": "kSyntheticHandMinDepthMeters",
        "maxDepthMeters": "kSyntheticHandMaxDepthMeters",
    }
    for key, constant in synthetic_number_constants.items():
        match = re.search(r"\b" + re.escape(constant) +
                          r"\s*=\s*(\d+(?:\.\d+)?)\s*;", server)
        actual = float(match.group(1)) if match else None
        if actual != synthetic_metadata[key]:
            mismatches.append({"syntheticHand": key, "source": actual,
                               "contract": synthetic_metadata[key]})
    if '"handstrack"' not in server or "HandFrameWire" not in server:
        mismatches.append({"syntheticHand": "frame transport"})
    synthetic_runtime_start = server.find("bool SyntheticHandInput::begin(")
    synthetic_runtime_end = server.find(
        "bool SyntheticHandInput::validateSequenceTiming(",
        synthetic_runtime_start)
    synthetic_runtime = (
        server[synthetic_runtime_start:synthetic_runtime_end]
        if synthetic_runtime_start >= 0
        and synthetic_runtime_end > synthetic_runtime_start else "")
    if (not synthetic_runtime or
            "HandRuntimeConfig::isGuestHandtrackingEnabled()" in
            synthetic_runtime):
        mismatches.append({
            "syntheticHand": "runtime Guest Hand Tracking toggle dependency"})
    if not re.search(
            r'data\.insert\(\s*"guestHandtrackingEnabled"\s*,\s*true\s*\)',
            server):
        mismatches.append({"syntheticHand": "compatibility readiness state"})
    if '"runtimeGuestHandtrackingEnabled"' not in server:
        mismatches.append({"syntheticHand": "runtime toggle diagnostic state"})
    joint_rules = contract.schema["x-handJoints"]
    gaze_rules = contract.schema["x-gazeInput"]
    if (synthetic_metadata.get("requiresRuntimeGuestHandtracking") is not False
            or gaze_rules.get("requiresRuntimeGuestHandtracking") is not False):
        mismatches.append({"syntheticHand": "runtime toggle contract"})
    gaze_constants = {
        "defaultDepthMeters": "kSyntheticGazeDefaultDepthMeters",
        "minDepthMeters": "kSyntheticGazeMinDepthMeters",
        "maxDepthMeters": "kSyntheticGazeMaxDepthMeters",
        "defaultLeaseMs": "kSyntheticHandDefaultLeaseMs",
        "minLeaseMs": "kSyntheticHandMinLeaseMs",
        "maxLeaseMs": "kSyntheticHandMaxLeaseMs",
        "maxKeyframes": "kSyntheticHandSequenceMaxKeyframes",
        "frameIntervalMs": "kSyntheticFrameIntervalMs",
    }
    for key, constant in gaze_constants.items():
        match = re.search(
            r"\b" + constant + r"\s*=\s*([0-9.eE+-]+)\s*;", server)
        if not match or float(match.group(1)) != gaze_rules[key]:
            mismatches.append({"gazeConstant": constant})
    if '"emueyetrack"' not in server:
        mismatches.append({"gaze": "frame transport"})
    if (gaze_rules.get("followTargets") != ["index_tip"]
            or '"index_tip"' not in server
            or "XR_HAND_JOINT_INDEX_TIP_EXT" not in server
            or "sendGazeFrameForTarget" not in server):
        mismatches.append({"gaze": "index-tip follow contract"})
    for reference, key in (
            ("#/$defs/gazeDepth/minimum", "minDepthMeters"),
            ("#/$defs/gazeDepth/maximum", "maxDepthMeters"),
            ("#/$defs/gazeRequest/properties/depthMeters/default", "defaultDepthMeters"),
            ("#/$defs/gazeRequest/properties/leaseMs/minimum", "minLeaseMs"),
            ("#/$defs/gazeRequest/properties/leaseMs/maximum", "maxLeaseMs"),
            ("#/$defs/gazeRequest/properties/leaseMs/default", "defaultLeaseMs"),
            ("#/$defs/gazeTrack/properties/keyframes/maxItems", "maxKeyframes")):
        if contract.resolve(reference) != gaze_rules[key]:
            mismatches.append({"gazeSchema": reference})
    for key, constant in (
            ("positionLimitMeters", "kSyntheticHandJointPositionLimitMeters"),
            ("minQuaternionNorm", "kSyntheticHandMinQuaternionNorm")):
        match = re.search(
            r"\b" + constant + r"\s*=\s*([0-9.eE+-]+)\s*;", server)
        if not match or float(match.group(1)) != joint_rules[key]:
            mismatches.append({"jointConstant": constant})
    if (contract.resolve("#/$defs/handJoints/minItems") != 26
            or contract.resolve("#/$defs/handJoints/maxItems") != 26
            or len(joint_rules["jointOrder"]) != 26):
        mismatches.append({"joints": "expected 26 OpenXR joint poses"})
    if (contract.resolve("#/$defs/handJointPose/properties/position/items/maximum")
            != joint_rules["positionLimitMeters"]):
        mismatches.append({"joints": "position limit mismatch"})
    for name, value in contract.schema["x-sourceConstants"].items():
        match = re.search(r"\b" + re.escape(name) + r"\s*=\s*(\d+)\s*;", server)
        if not match or int(match.group(1)) != value:
            mismatches.append({"constant": name, "expected": value,
                               "source": int(match.group(1)) if match else None})
    framing_checks = (
        (r"kJsonCommand\s*=\s*(\d+)", contract.transport["requestCommand"]),
        (r"kLegacyCommand\s*=\s*(\d+)", 1),
    )
    for pattern, expected_value in framing_checks:
        match = re.search(pattern, header)
        if not match or int(match.group(1)) != expected_value:
            mismatches.append({"framing": pattern})
    limit = re.search(r"kMaxPayloadSize\s*=\s*(\d+)\s*\*\s*(\d+)", header)
    if not limit or int(limit.group(1)) * int(limit.group(2)) != contract.transport["maxRequestBytes"]:
        mismatches.append({"framing": "kMaxPayloadSize"})
    # The check intentionally fails on formatting it cannot recognize.
    if not re.search(r"kMaxGuestTapActionId\s*=\s*\(1ULL\s*<<\s*53\)\s*-\s*1", server):
        mismatches.append({"constant": "kMaxGuestTapActionId"})
    if not re.search(r"kMaxSyntheticHandActionId\s*=\s*\(1ULL\s*<<\s*53\)\s*-\s*1", server):
        mismatches.append({"constant": "kMaxSyntheticHandActionId"})
    bindings = {
        "#/$defs/hold/minimum": "kGuestTapMinHoldMs",
        "#/$defs/hold/maximum": "kGuestTapMaxHoldMs",
        "#/$defs/hold/default": "kGuestTapDefaultHoldMs",
        "#/$defs/dragRequest/properties/path/maxItems": "kGuestDragMaxPoints",
        "#/$defs/dragRequest/properties/path/x-minDurationMs": "kGuestDragMinDurationMs",
        "#/$defs/point/properties/atMs/maximum": "kGuestDragMaxDurationMs",
        "#/$defs/handSequenceRequest/properties/tracks/maxItems":
            "kSyntheticHandSequenceMaxTracks",
        "#/$defs/handTrack/properties/keyframes/maxItems":
            "kSyntheticHandSequenceMaxKeyframes",
        "#/$defs/handTrack/properties/keyframes/x-minDurationMs":
            "kSyntheticHandSequenceMinDurationMs",
        "#/$defs/handKeyframe/properties/atMs/maximum":
            "kSyntheticHandSequenceMaxDurationMs",
        "#/$defs/trajectoryDuration/minimum":
            "kSyntheticHandSequenceMinDurationMs",
        "#/$defs/trajectoryDuration/maximum":
            "kSyntheticHandSequenceMaxDurationMs",
        "#/$defs/trajectoryDuration/default":
            "kSyntheticHandTrajectoryDefaultDurationMs",
        "#/$defs/circleTrajectory/properties/turns/maximum":
            "kSyntheticHandTrajectoryMaxTurns",
        "#/$defs/pushPullTrajectory/properties/cycles/maximum":
            "kSyntheticHandPushPullMaxCycles",
        "#/$defs/probeRequest/properties/maxDurationMs/minimum": "kAudioCaptureMinTimeoutMs",
        "#/$defs/probeRequest/properties/maxDurationMs/maximum": "kAudioCaptureMaxTimeoutMs",
        "#/$defs/probeRequest/properties/maxDurationMs/default": "kAudioCaptureDefaultTimeoutMs",
        "#/x-inputAction/historyCapacity": "kGuestTapHistoryCapacity",
        "#/x-inputAction/dragFrameTargetMs": "kGuestDragFrameIntervalMs",
        "#/x-transport/protocolVersion": "kProtocolVersion",
    }
    for reference, constant in bindings.items():
        if contract.resolve(reference) != contract.schema["x-sourceConstants"][constant]:
            mismatches.append({"schema": reference, "constant": constant})
    if mismatches:
        raise ClientError("contract", "Source contract mismatch; inspect changes before updating",
                          mismatches=mismatches)
    return {"ok": True, "data": {"sourceDir": str(source.resolve()),
                                "operations": len(operations), "capabilities": len(capabilities),
                                "constants": len(contract.schema["x-sourceConstants"]),
                                "scenes": len(source_scenes),
                                "gazeConstants": len(gaze_constants),
                                "scope": "operations, capabilities, scenes, synthetic hands, gaze, trajectories and constants"}}


class _SelfTestServer:
    """Ephemeral loopback peer; never connects to a running emulator."""

    def __init__(self, behavior="normal", ui_control=True, supported=True, states=None,
                 missing_capabilities=()):
        self.behavior = behavior
        self.ui_control = ui_control
        self.supported = supported
        self.missing_capabilities = tuple(missing_capabilities)
        self.states = list(states or ["completed"])
        self.requests = []
        self.errors = []
        self.stop = threading.Event()
        self.listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen()
        self.listener.settimeout(0.05)
        self.port = self.listener.getsockname()[1]
        self.thread = threading.Thread(target=self.serve, daemon=True)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, exc_type, exc, traceback):
        self.stop.set()
        self.thread.join(2)
        self.listener.close()
        if self.thread.is_alive() or (self.errors and exc_type is None):
            raise ClientError("contract", "Self-test peer failed", errors=self.errors)

    def serve(self):
        while not self.stop.is_set():
            try:
                connection, _address = self.listener.accept()
            except socket.timeout:
                continue
            with connection:
                try:
                    self.respond(connection)
                except OSError:
                    # Expected when testing client deadlines or malformed frames.
                    continue
                except Exception as exc:
                    self.errors.append(repr(exc))

    def respond(self, connection):
        deadline = time.monotonic() + 1
        command, length = struct.unpack(">II", recv_exact(connection, 8, deadline))
        if command != 2 or length > 65536:
            raise ValueError("unexpected request framing")
        request = load_json(recv_exact(connection, length, deadline).decode("utf-8"))
        self.requests.append(request)
        operation = request["op"]
        if operation == "get_state":
            caps = {"schemaVersion": 1}
            for name in Contract().schema["x-capabilities"]:
                caps[name] = {"version": 1, "supported": self.supported}
            if self.behavior == "no_joints":
                caps.pop("hand_joint_keyframes_v1")
            if self.behavior == "no_gaze":
                caps.pop("gaze_input_v1")
            if self.behavior == "no_root_transform":
                caps.pop("hand_root_transform_v1")
            for name in self.missing_capabilities:
                caps.pop(name, None)
            data = {"uiControlEnabled": self.ui_control, "capabilities": caps}
            if self.behavior == "no_manifest":
                data.pop("capabilities")
        elif operation in ("get_input_action", "get_hand_action", "get_hmd_action"):
            state = self.states[0]
            if len(self.states) > 1:
                self.states.pop(0)
            data = {"actionId": 41, "state": state, "guestResultAvailable": False}
            if operation == "get_hmd_action":
                data["stage"] = data.pop("state")
            if state == "failed":
                data["error"] = "simulated release failure"
        elif (operation == "invoke_cmd" and request["cmd"] == "TOOL_GET_RECORDING_STATE"):
            state = self.states[0]
            active = state != "Idle"
            path = ""
            source = ""
            if active:
                path = "/tmp/current.mp4"
                source = "Ui" if self.behavior == "recording_ui" else "Command"
            elif self.behavior == "recording_history":
                path = "/tmp/previous.mp4"
            data = {"accepted": True, "cmd": request["cmd"], "state": state,
                    "recording": active, "source": source, "filePath": path, "format": "mp4"}
            if self.behavior == "legacy_recording":
                data = {"accepted": True, "cmd": request["cmd"]}
        elif (operation == "invoke_cmd" and
              request["cmd"] in ("TOOL_RECORD_SCREEN", "TOOL_STOP_RECORD")):
            recording = request["cmd"] == "TOOL_RECORD_SCREEN"
            extra = request.get("extra")
            file_path = extra.get("filePath") if isinstance(extra, dict) else extra
            data = {"accepted": True, "cmd": request["cmd"],
                    "recording": recording, "format": "mp4",
                    "filePath": file_path or "/tmp/default.mp4"}
            if self.behavior == "legacy_recording":
                data = {"accepted": True, "cmd": request["cmd"]}
        elif (operation == "invoke_cmd" and
              request["cmd"] == "TOOL_SCREENSHOT" and
              self.behavior in ("legacy_screenshot", "no_manifest")):
            data = {"accepted": True, "cmd": "TOOL_SCREENSHOT"}
        else:
            data = {"accepted": True, "actionId": 41, "state": "aiming", "echo": request}
        response = {"protocolVersion": 1, "requestId": request["requestId"],
                    "ok": True, "data": data, "result": data}
        behavior = self.behavior
        if (behavior == "recording_rejected" and operation == "invoke_cmd" and
                request["cmd"] in ("TOOL_RECORD_SCREEN", "TOOL_STOP_RECORD")):
            data["accepted"] = False
            response["ok"] = False
            response["error"] = "Recording request rejected"
        if behavior == "lost_input":
            behavior = "truncate" if operation.startswith("inject_") else "normal"
        if behavior == "lost_hmd_write":
            behavior = "truncate" if operation == "move_hmd" else "normal"
        if behavior == "unknown_action" and operation == "get_input_action":
            response = {"protocolVersion": 1, "requestId": request["requestId"],
                        "ok": False, "error": "unknown actionId"}
        if behavior == "wrong_id":
            response["requestId"] = "not-the-request"
        if behavior == "wrong_version":
            response["protocolVersion"] = 2
        if behavior == "mirror":
            response["result"] = {}
        payload = json.dumps(response, ensure_ascii=False).encode("utf-8")
        if behavior == "bad_json":
            payload = b'{"ok":'
        if behavior == "bad_utf8":
            payload = b"\xff"
        frame = struct.pack(">I", len(payload)) + payload
        if behavior == "oversized":
            frame = struct.pack(">I", 4194305)
        if behavior == "truncate":
            frame = frame[:7]
        if behavior == "stall":
            self.stop.wait(0.25)
            return
        if behavior == "slow_header":
            for part in frame[:4]:
                connection.sendall(bytes([part]))
                if self.stop.wait(0.04):
                    return
            return
        if behavior == "fragment":
            for offset in range(0, len(frame), 7):
                connection.sendall(frame[offset:offset + 7])
            return
        connection.sendall(frame)


def _expect_error(kind, function, *args, **kwargs):
    try:
        function(*args, **kwargs)
    except ClientError as exc:
        if exc.kind == kind:
            return exc
        raise ClientError("contract", "Self-test error kind mismatch",
                          expected=kind, actual=exc.as_json()) from exc
    raise ClientError("contract", "Self-test expected error: " + kind)


def _require(condition, message):
    if not condition:
        raise ClientError("contract", "Self-test failed: " + message)

def hand_authoring_self_test():
    contract = Contract()
    passed = []
    joints = [{"position": [index * 0.002, 0, 0], "rotation": [0, 0, 0, 1]}
              for index in range(26)]
    frames = [
        {"atMs": 0, "x": 0.5, "y": 0.5, "depthMeters": 0.5,
         "gesture": "open", "joints": joints},
        {"atMs": 100, "x": 0.5, "y": 0.5, "depthMeters": 0.5,
         "gesture": "release", "poseId": "snapshot",
         "rootTransform": {"rotation": [0, 0, 1, 0]}}
    ]
    sequence = {"op": "inject_hand_sequence", "tracks": [{"hand": "right", "keyframes": frames}]}
    contract.canonicalize(sequence)
    passed.append("SDK accepts mixed inline joints and immutable pose references")
    registration = {"op": "hand_pose/put", "poseId": "snapshot",
                    "hand": "right", "joints": joints}
    with _SelfTestServer() as peer:
        Client(port=peer.port).request(registration)
        puts = [r for r in peer.requests if r["op"] == "hand_pose/put"]
        _require(len(puts) == 1 and puts[0]["poseId"] == "snapshot"
                 and puts[0]["joints"] == joints,
                 "named pose registration must reach the server intact")
    passed.append("SDK accepts an explicit destination ID for pose registration")
    invalid = []
    for root in ({"rotation": [0, 0, 0, 0]}, {"pivotJoint": 26},
                 {"translationMeters": [2.01, 0, 0]}, {"scale": 2}):
        request = copy.deepcopy(sequence)
        request["tracks"][0]["keyframes"][1]["rootTransform"] = root
        invalid.append(request)
    request = copy.deepcopy(sequence)
    request["tracks"][0]["keyframes"][1]["rootTransform"] = {"pivotJoint": 0}
    invalid.append(request)
    request = copy.deepcopy(sequence)
    request["tracks"][0]["keyframes"][1]["joints"] = joints
    invalid.append(request)
    request = copy.deepcopy(sequence)
    request["tracks"][0]["keyframes"][0].pop("joints")
    invalid.append(request)
    for request in invalid:
        _expect_error("validation", contract.canonicalize, request)
    passed.append("SDK rejects ambiguous sources, invalid root transforms and pivot changes")
    held = {"op": "set_synthetic_hand_frame", "hands": [
        {"hand": "left", "joints": joints}, {"hand": "right", "poseId": "snapshot"}]}
    contract.canonicalize(held)
    _expect_error("validation", contract.canonicalize, dict(held, hand="right"))
    duplicate = copy.deepcopy(held)
    duplicate["hands"][1]["hand"] = "left"
    _expect_error("validation", contract.canonicalize, duplicate)
    passed.append("SDK enforces dual-hand shape and single/dual mutual exclusion")
    projection = {"op": "project_hand_pose", "timelineId": "t", "sampleTimesMs": [0, 100]}
    contract.canonicalize(projection)
    contract.canonicalize({"op": "project_hand_pose", "poses": [
        {"joints": [{"position": [0, 0, -1]}] * 26}, {"poseId": "snapshot"}]})
    _expect_error("validation", contract.canonicalize, dict(projection, sampleTimesMs=[0] * 17))
    _expect_error("validation", contract.canonicalize, dict(projection, joints=joints))
    _expect_error("validation", contract.canonicalize, dict(projection, extraPoints=[[0, 0, 0]] * 33))
    passed.append("SDK bounds preview batches and preserves position-only legacy projections")
    dry_run = {"op": "hand_timeline/commit", "timelineId": "t", "dryRun": True}
    _require(contract.read_only(dry_run), "dry-run is read-only for transport uncertainty")
    _require(not contract.read_only(dict(dry_run, dryRun=False)), "commit remains a write")
    with _SelfTestServer(ui_control=False) as peer:
        client = Client(port=peer.port)
        client.hand_timeline_commit("t", dry_run=True)
        _require(sum(r["op"] == "hand_timeline/commit" for r in peer.requests) == 1,
                 "dry-run reaches TCP without UI permission")
        _expect_error("precondition", client.hand_timeline_commit, "t")
    passed.append("SDK dry-run bypasses UI permission while execution still requires it")
    with _SelfTestServer(behavior="no_root_transform") as peer:
        client = Client(port=peer.port)
        _expect_error("precondition", client.request, sequence)
        _require(all(r["op"] == "get_state" for r in peer.requests),
                 "unsupported transform must not be silently sent")
    passed.append("SDK capability preflight prevents root-transform downgrade")
    contract.canonicalize({"op": "get_hand_action", "diagnostics": True, "maxDetails": 128})
    _expect_error("validation", contract.canonicalize,
                  {"op": "get_hand_action", "maxDetails": 1})
    _expect_error("validation", contract.canonicalize,
                  {"op": "get_hand_action", "diagnostics": True, "maxDetails": 129})
    _expect_error("validation", contract.canonicalize, {"op": "stop_hand_action", "actionId": 0})
    with _SelfTestServer() as peer:
        client = Client(port=peer.port)
        client.set_synthetic_hand_frames(held["hands"], record_diagnostics=True)
        client.stop_hand_action(41)
        client.get_hand_action(41, diagnostics=True, max_details=128)
        writes = [r for r in peer.requests if r["op"] == "stop_hand_action"]
        _require(len(writes) == 1 and writes[0]["actionId"] == 41, "stop targets a known action once")
    passed.append("SDK carries dual pose, action-scoped stop and bounded diagnostics over TCP")
    with _SelfTestServer(behavior="truncate") as peer:
        client = Client(port=peer.port)
        error = _expect_error("transport", client._exchange, contract.canonicalize(dry_run))
        _require(error.details["outcomeUnknown"] is False, "lost dry-run response cannot inject input")
    passed.append("SDK lost dry-run response stays read-only without automatic retry")
    return passed


def hand_extension_preflight_self_test():
    frames = [
        {"atMs": 0, "x": 0.5, "y": 0.5, "depthMeters": 0.5, "gesture": "open"},
        {"atMs": 1000, "x": 0.5, "y": 0.5, "depthMeters": 0.5, "gesture": "release"},
    ]
    template = {"op": "inject_hand_sequence",
                "tracks": [{"hand": "right", "keyframes": frames}]}
    poses = copy.deepcopy(template)
    for frame in poses["tracks"][0]["keyframes"]:
        frame["poseId"] = "snapshot"
    rated = dict(template, playbackRate=0.1)
    combined = dict(poses, playbackRate=0.1)
    extensions = ("hand_playback_rate_v1", "hand_pose_reference_v1")
    passed = []
    for capability, request in zip(extensions, (rated, poses)):
        with _SelfTestServer(missing_capabilities=(capability,)) as peer:
            client = Client(port=peer.port)
            for candidate in (request, combined):
                error = _expect_error("precondition", client.request, candidate)
                _require(error.details.get("capability") == capability,
                         "each sequence extension requires its own capability")
            _require(len(peer.requests) == 2 and
                     all(r["op"] == "get_state" for r in peer.requests),
                     "unsupported sequence fields must never reach the write path")
        passed.append("SDK blocks missing " + capability + " before sequence submission")
    inline = copy.deepcopy(template)
    for frame in inline["tracks"][0]["keyframes"]:
        frame["joints"] = [
            {"position": [index * 0.002, 0, 0], "rotation": [0, 0, 0, 1]}
            for index in range(26)]
    with _SelfTestServer(missing_capabilities=extensions) as peer:
        client = Client(port=peer.port)
        client.request(template)
        client.request(inline)
        writes = [r for r in peer.requests if r["op"] == "inject_hand_sequence"]
        _require(len(writes) == 2, "legacy template and inline joints remain usable")
    passed.append("SDK preserves legacy sequences without extension capabilities")
    with _SelfTestServer() as peer:
        client = Client(port=peer.port)
        for request in (rated, poses, combined):
            response = client.request(request)
            echoed = response["data"]["echo"]
            _require(all(echoed[key] == value for key, value in request.items()),
                     "supported sequence extensions reach TCP unchanged")
        _require(sum(r["op"] == "inject_hand_sequence" for r in peer.requests) == 3,
                 "supported sequences submit once")
    passed.append("SDK submits supported playback rates and pose references unchanged")
    return passed


def hmd_control_self_test():
    contract = Contract()
    passed = []
    valid = [
        {"op": "get_hmd_pose"},
        {"op": "get_hmd_action"},
        {"op": "get_hmd_action", "actionId": 9007199254740991},
        {"op": "stop_hmd_action", "actionId": 1},
        {"op": "set_hmd_pose", "positionMeters": [-100, 0, 100], "rotation": [0, 0, 0, 2]},
        {"op": "set_hmd_pose", "positionMeters": [0, 0, 0], "rotation": [1e308, 0, 0, 1e308]},
        {"op": "move_hmd", "rotationDegrees": [-8, 0, 0]},
        {"op": "move_hmd", "translationMeters": [-10, 0, 10],
         "space": "tracking", "durationMs": 100, "easing": "linear"},
        {"op": "move_hmd", "translationMeters": [0, 0, 0],
         "rotationDegrees": [-180, 0, 180], "durationMs": 30000},
    ]
    for request in valid:
        contract.canonicalize(request)
    invalid = [
        {"op": "move_hmd"},
        {"op": "get_hmd_pose", "space": "local"},
        {"op": "stop_hmd_action"},
        {"op": "stop_hmd_action", "actionId": 0},
        {"op": "get_hmd_action", "actionId": True},
        {"op": "get_hmd_action", "actionId": 1.5},
        {"op": "get_hmd_action", "actionId": 9007199254740992},
        {"op": "set_hmd_pose", "positionMeters": [0, 0, 0]},
    ]
    for vector in ([0, 0], [0, 0, 0, 0], None, [True, 0, 0], [math.nan, 0, 0]):
        invalid.append({"op": "move_hmd", "translationMeters": vector})
    for field, value in (("space", "world"), ("easing", "ease"), ("space", None),
                         ("durationMs", 99), ("durationMs", 30001),
                         ("durationMs", 100.5), ("durationMs", True),
                         ("rotationDegrees", [181, 0, 0]),
                         ("translationMeters", [10.001, 0, 0])):
        invalid.append(dict({"op": "move_hmd", "rotationDegrees": [-8, 0, 0]},
                            **{field: value}))
    for rotation in ([0, 0, 0, 0], [0, 0, 0, 1e-6], [0, 0, 0],
                     [0, 0, 0, math.inf], [0, False, 0, 1], [10**309, 0, 0, 1]):
        invalid.append({"op": "set_hmd_pose", "positionMeters": [0, 0, 0],
                        "rotation": rotation})
    invalid.append({"op": "set_hmd_pose", "positionMeters": [100.001, 0, 0],
                    "rotation": [0, 0, 0, 1]})
    for request in invalid:
        _expect_error("validation", contract.canonicalize, request)
    passed.append("HMD request shapes, finite values, quaternion norm and inclusive bounds")
    with _SelfTestServer(states=["running", "completed"]) as peer:
        client = Client(port=peer.port)
        response = client.move_hmd(rotation_degrees=[-8, 0, 0], wait=True)
        _require(response["data"]["stage"] == "completed", "HMD wait completion")
        writes = [request for request in peer.requests if request["op"] == "move_hmd"]
        _require(len(writes) == 1 and writes[0]["rotationDegrees"] == [-8, 0, 0],
                 "HMD wait submits once and preserves degrees")
        client.set_hmd_pose([0, 0, 0], [0, 0, 0, 1])
        client.get_hmd_pose()
        client.get_hmd_action(41)
        client.stop_hmd_action(41)
    passed.append("HMD SDK methods and wait use stage without resubmitting")
    for terminal in ("completed", "stopped"):
        with _SelfTestServer(states=[terminal]) as peer:
            response = Client(port=peer.port).wait_hmd_action(41)
            _require(response["data"]["stage"] == terminal, "HMD terminal state retained")
    with _SelfTestServer(states=["failed"]) as peer:
        error = _expect_error("action_failed", Client(port=peer.port).wait_hmd_action, 41)
        _require(error.details["outcomeUnknown"] is False, "HMD failure is known")
    passed.append("HMD completed/stopped return and failed propagates")
    with _SelfTestServer(states=["running"]) as peer:
        _expect_error("wait_timeout", Client(port=peer.port).wait_hmd_action,
                      41, timeout=0.1)
        _require(all(request["op"] in ("get_state", "get_hmd_action")
                     for request in peer.requests), "HMD timeout does not cancel")
    passed.append("HMD wait timeout neither cancels nor retries input")
    with _SelfTestServer(ui_control=False) as peer:
        client = Client(port=peer.port)
        client.get_hmd_pose()
        client.get_hmd_action()
        _expect_error("precondition", client.move_hmd, rotation_degrees=[-8, 0, 0])
        _require(not any(request["op"] == "move_hmd" for request in peer.requests),
                 "HMD UI gate blocks writes")
    passed.append("HMD reads work with UI control disabled; writes fail preflight")
    with _SelfTestServer(supported=False) as peer:
        _expect_error("precondition", Client(port=peer.port).get_hmd_pose)
    passed.append("HMD capability preflight rejects unsupported servers")
    with _SelfTestServer(behavior="lost_hmd_write") as peer:
        error = _expect_error("transport", Client(port=peer.port).move_hmd,
                              rotation_degrees=[-8, 0, 0])
        _require(error.details["outcomeUnknown"] is True, "lost HMD response is uncertain")
        _require([request["op"] for request in peer.requests] == ["get_state", "move_hmd"],
                 "lost HMD write is never retried")
    passed.append("Lost HMD write response preserves uncertainty without retry")
    return passed


def hand_model_visibility_self_test():
    contract = Contract()
    contract.canonicalize({"op": "get_hand_model_visibility"})
    for mode in ("auto", "show", "hide"):
        contract.canonicalize({"op": "set_hand_model_visibility", "mode": mode})
    for request in (
        {"op": "set_hand_model_visibility"},
        {"op": "set_hand_model_visibility", "mode": True},
        {"op": "set_hand_model_visibility", "mode": "on"},
        {"op": "get_hand_model_visibility", "mode": "show"},
    ):
        _expect_error("validation", contract.canonicalize, request)
    with _SelfTestServer(ui_control=False) as peer:
        client = Client(port=peer.port)
        client.get_hand_model_visibility()
        _expect_error("precondition", client.set_hand_model_visibility, "show")
        _require(not any(r["op"] == "set_hand_model_visibility" for r in peer.requests),
                 "hand model writes require UI control")
    with _SelfTestServer(supported=False) as peer:
        _expect_error("precondition", Client(port=peer.port).set_hand_model_visibility, "show")
    with _SelfTestServer() as peer:
        client = Client(port=peer.port)
        for mode in ("show", "hide", "auto"):
            client.set_hand_model_visibility(mode)
        writes = [r for r in peer.requests if r["op"] == "set_hand_model_visibility"]
        _require([r["mode"] for r in writes] == ["show", "hide", "auto"],
                 "hand model modes are sent once and unchanged")
    return ["Hand model contract, capability/UI gates and SDK methods"]


def self_test():
    passed = (hand_authoring_self_test() + hand_extension_preflight_self_test()
              + hmd_control_self_test() + hand_model_visibility_self_test())
    contract = Contract()
    tap = {"op": "inject_guest_tap", "source": "controller", "hand": "right", "x": 0.5, "y": 0.5}
    path = [{"x": 0.2, "y": 0.3, "atMs": 0}, {"x": 0.7, "y": 0.3, "atMs": 60}]
    drag = {"op": "inject_guest_drag", "source": "controller", "hand": "right", "path": path}
    hand_keyframes = [
        {"atMs": 0, "x": 0.2, "y": 0.5, "depthMeters": 0.5,
         "gesture": "open"},
        {"atMs": 500, "x": 0.8, "y": 0.5, "depthMeters": 0.35,
         "gesture": "pinch"},
        {"atMs": 800, "x": 0.5, "y": 0.3, "depthMeters": 0.6,
         "gesture": "release"},
    ]
    hand_sequence = {
        "op": "inject_hand_sequence",
        "tracks": [{"hand": "right", "keyframes": hand_keyframes}],
    }
    joint_sequence = copy.deepcopy(hand_sequence)
    for frame in joint_sequence["tracks"][0]["keyframes"]:
        frame["joints"] = [
            {"position": [index * 0.002, 0.01, -0.02],
             "rotation": [0, 0, 0, 1]}
            for index in range(26)]
    contract.canonicalize(joint_sequence)
    invalid_joints = []
    for bad_joints in (
            [], joint_sequence["tracks"][0]["keyframes"][0]["joints"][:25],
            [{"position": [0, 0, 0], "rotation": [0, 0, 0, 0]}] * 26,
            [{"position": [0, 0, 0], "rotation": [0, 0, 0, 1e-7]}] * 26,
            [{"position": [0, 0, 2.1], "rotation": [0, 0, 0, 1]}] * 26,
            [{"position": [True, 0, 0], "rotation": [0, 0, 0, 1]}] * 26,
            [{"position": [0, 0, 0], "rotation": [0, 0, 1]}] * 26,
            [{"position": [0, 0, 0], "rotation": [0, 0, 0, float("nan")]}] * 26):
        invalid_request = copy.deepcopy(joint_sequence)
        invalid_request["tracks"][0]["keyframes"][1]["joints"] = bad_joints
        invalid_joints.append(invalid_request)
    missing_joints = copy.deepcopy(joint_sequence)
    del missing_joints["tracks"][0]["keyframes"][1]["joints"]
    invalid_joints.append(missing_joints)
    oversized_joints = copy.deepcopy(joint_sequence)
    oversized_joints["tracks"][0]["keyframes"] = [
        dict(joint_sequence["tracks"][0]["keyframes"][0],
             atMs=index * 100, gesture="release" if index == 127 else "open")
        for index in range(128)]
    invalid_joints.append(oversized_joints)
    for invalid_request in invalid_joints:
        _expect_error("validation", contract.canonicalize, invalid_request)
    passed.append("26 joint count, quaternion norm, finite bounds, full tracks and byte limit")
    hand_trajectories = {
        "line": {
            "type": "line", "hand": "right",
            "start": {"x": 0.2, "y": 0.5, "depthMeters": 0.5},
            "end": {"x": 0.8, "y": 0.5, "depthMeters": 0.4},
        },
        "circle": {
            "type": "circle", "hand": "right",
            "center": {"x": 0.5, "y": 0.5},
            "radius": 0.2, "depthMeters": 0.5,
        },
        "spiral": {
            "type": "spiral", "hand": "right",
            "center": {"x": 0.5, "y": 0.5},
            "startRadius": 0.05, "endRadius": 0.25,
            "startDepthMeters": 0.6, "endDepthMeters": 0.3,
        },
        "push_pull": {
            "type": "push_pull", "hand": "right", "x": 0.5, "y": 0.5,
            "nearDepthMeters": 0.2, "farDepthMeters": 0.8,
        },
        "two_hand_scale": {
            "type": "two_hand_scale",
            "center": {"x": 0.5, "y": 0.5},
            "startSpan": 0.2, "endSpan": 0.6,
        },
    }
    contract.canonicalize(drag)
    contract.canonicalize(hand_sequence)
    for trajectory in hand_trajectories.values():
        contract.canonicalize({
            "op": "inject_hand_trajectory", "trajectory": trajectory})
    for duration in (60, 60.0, 6e1):
        contract.canonicalize({
            "op": "inject_hand_trajectory",
            "trajectory": dict(hand_trajectories["spiral"],
                               durationMs=duration, turns=3)})
    contract.canonicalize({
        "op": "inject_hand_trajectory",
        "trajectory": dict(hand_trajectories["circle"],
                           center={"x": 0.499, "y": 0.5},
                           radius=0.5, startAngleDegrees=7.5)})
    passed.append("integer-valued float duration and sampled circle boundary regressions")
    contract.canonicalize(dict(
        hand_sequence,
        tracks=[
            {"hand": "left", "keyframes": hand_keyframes},
            {"hand": "right", "keyframes": hand_keyframes},
        ]))
    contract.canonicalize({"op": "set_scene", "scene": "livingroom_day"})
    contract.canonicalize({"op": "get_scene"})
    contract.canonicalize({
        "op": "set_scene", "scene": "custom", "imagePath": "/tmp/skybox.png"})
    contract.canonicalize({
        "op": "set_hand_gesture", "hand": "right", "gesture": "open",
        "x": 0.5, "y": 0.5, "depthMeters": 0.5, "leaseMs": 2000,
    })
    contract.canonicalize({
        "op": "set_hand_gesture", "hand": "right", "gesture": "release",
    })
    invalid = [
        dict(tap, x=True), dict(tap, x=float("nan")), dict(tap, y=1.01),
        dict(tap, holdMs=59), dict(tap, holdMs=80.5), dict(tap, extra="ignored?"),
        dict(tap, version=True), dict(tap, requestId=3),
        dict(drag, path=[path[0]]), dict(drag, path=[path[0]] * 65),
        dict(drag, path=[path[0], dict(path[1], atMs=0)]),
        dict(drag, path=[dict(path[0], atMs=1), path[1]]),
        dict(drag, path=[path[0], dict(path[1], atMs=59)]),
        dict(drag, path=[path[0], dict(path[1], atMs=10001)]),
        {"op": "set_combo", "target": "combo", "index": 1, "text": "two"},
        {"op": "set_scene", "scene": "unknown"},
        {"op": "set_scene", "scene": "custom"},
        {"op": "set_scene", "scene": "custom", "imagePath": ""},
        {"op": "set_scene", "scene": "bedroom_day", "imagePath": "/tmp/skybox.png"},
        {"op": "set_hand_gesture", "hand": "right", "gesture": "unknown"},
        {"op": "set_hand_gesture", "hand": "right", "gesture": "release", "x": 0.5},
        dict(hand_sequence, tracks=[
            {"hand": "right", "keyframes": [dict(hand_keyframes[0], atMs=1),
                                             hand_keyframes[-1]]}]),
        dict(hand_sequence, tracks=[
            {"hand": "right", "keyframes": [hand_keyframes[0],
                                             dict(hand_keyframes[-1], atMs=0)]}]),
        dict(hand_sequence, tracks=[
            {"hand": "right", "keyframes": [
                dict(hand_keyframes[0], gesture="release"),
                hand_keyframes[-1]]}]),
        dict(hand_sequence, tracks=[
            {"hand": "right", "keyframes": [
                hand_keyframes[0], dict(hand_keyframes[-1], gesture="pinch")]}]),
        dict(hand_sequence, tracks=[
            {"hand": "right", "keyframes": [
                hand_keyframes[0], dict(hand_keyframes[-1], atMs=59)]}]),
        dict(hand_sequence, tracks=[
            {"hand": "left", "keyframes": hand_keyframes},
            {"hand": "left", "keyframes": hand_keyframes}]),
        {"op": "inject_hand_trajectory", "trajectory":
            dict(hand_trajectories["circle"],
                 center={"x": 0.1, "y": 0.5}, radius=0.2)},
        {"op": "inject_hand_trajectory", "trajectory":
            dict(hand_trajectories["push_pull"],
                 nearDepthMeters=0.8, farDepthMeters=0.2)},
        {"op": "inject_hand_trajectory", "trajectory":
            dict(hand_trajectories["two_hand_scale"], endSpan=0.2)},
        {"op": "invoke_cmd", "cmd": "TOOL_HOME"},
        {"op": "run_probe", "capability": "language_state_v1", "action": "sample", "expected": True},
        {"op": "get_widget", "target": "中" * 22000},
    ]
    for request in invalid:
        _expect_error("validation", contract.canonicalize, request)
    for text in ('{"x":NaN}', '{"x":1e999}', '[]invalid'):
        _expect_error("validation", load_json, text)
    canonical = contract.canonicalize({"action": "query", "objectName": "音频"})
    _require(canonical["op"] == "get_widget" and canonical["target"] == "音频", "aliases")
    passed.append("request boundaries, cross-point timing, UTF-8 byte limit and aliases")
    _expect_error("validation", contract.canonicalize,
                  {"op": "capture_screenshot"})
    for file_path in (" ", None, 1, "/tmp/image.jpg", "/tmp/im\0age.png"):
        _expect_error("validation", contract.canonicalize,
                      {"op": "invoke_cmd", "cmd": "TOOL_SCREENSHOT",
                       "extra": file_path})
    for options in ({"filePath": 1}, {"force16By9": "true"},
                    {"unexpected": True}):
        _expect_error("validation", contract.canonicalize,
                      {"op": "invoke_cmd", "cmd": "TOOL_SCREENSHOT",
                       "extra": options})
    for file_path in (None, "", "/tmp/截图.png", "C:\\Pictures\\xxx.png"):
        with _SelfTestServer() as peer:
            client = Client(port=peer.port)
            response = client.capture_screenshot(file_path)
            expected = {"op": "invoke_cmd", "cmd": "TOOL_SCREENSHOT"}
            if file_path is not None:
                expected["extra"] = file_path
            echo = response["data"]["echo"]
            _require(all(echo[key] == value for key, value in expected.items()),
                     "screenshot path forwarding")
            _require(("extra" in echo) == (file_path is not None),
                     "screenshot default path omission")
            _require([item["op"] for item in peer.requests] ==
                     ["get_state", "invoke_cmd"],
                     "screenshot preflight and single submission")
    for file_path, force_16_by_9 in ((None, True),
                                     ("/tmp/custom.png", False)):
        with _SelfTestServer() as peer:
            response = Client(port=peer.port).capture_screenshot(
                file_path, force_16_by_9)
            sent = response["data"]["echo"]
            expected = {"force16By9": force_16_by_9}
            if file_path is not None:
                expected["filePath"] = file_path
            _require(sent["extra"] == expected,
                     "screenshot 16:9 option forwarding")
    for behavior, supported in (("legacy_screenshot", True),
                                ("no_manifest", True), ("normal", False)):
        for file_path in (None, "", "/tmp/custom.png"):
            with _SelfTestServer(behavior, supported=supported) as peer:
                response = Client(port=peer.port).capture_screenshot(file_path)
                _require(response["data"]["accepted"] is True and
                         "filePath" not in response["data"] and
                         "saved" not in response["data"],
                         "legacy screenshot only returns command acceptance")
                sent = peer.requests[-1]
                _require(sent.get("extra") == file_path and
                         ("extra" in sent) == (file_path is not None),
                         "legacy screenshot path forwarded without capability checks")
                _require([item["op"] for item in peer.requests] ==
                         ["get_state", "invoke_cmd"],
                         "legacy screenshot submitted once")
    with _SelfTestServer(ui_control=False) as peer:
        _expect_error("precondition",
                      Client(port=peer.port).capture_screenshot)
        _require(len(peer.requests) == 1, "disabled screenshot not sent")
    passed.append("screenshot paths, optional default and UI preflight")
    passed.append("legacy screenshots submit once without capability checks or fabricated paths")
    for recording_path in (" ", 1, "/tmp/video.png", "/tmp/vi\0deo.mp4", "/tmp/video.MP4"):
        _expect_error("validation", contract.canonicalize,
                      {"op": "invoke_cmd", "cmd": "TOOL_RECORD_SCREEN",
                       "extra": recording_path})
    for options in ({"filePath": 1}, {"force16By9": "false"},
                    {"captureCursor": "true"},
                    {"unexpected": False}):
        _expect_error("validation", contract.canonicalize,
                      {"op": "invoke_cmd", "cmd": "TOOL_RECORD_SCREEN",
                       "extra": options})
    for extra in (None, 1, "/tmp/video.mp4"):
        contract.canonicalize(
            {"op": "invoke_cmd", "cmd": "TOOL_STOP_RECORD", "extra": extra})
    for recording_path in (None, "", "/tmp/录屏 空格.mp4", "C:\\Videos\\video.mp4"):
        with _SelfTestServer() as peer:
            client = Client(port=peer.port)
            result = client.start_recording(recording_path)["data"]
            _require(result["recording"] is True, "recording start accepted")
            sent = peer.requests[-1]
            _require(("extra" in sent) == (recording_path is not None) and
                     sent.get("extra") == recording_path, "recording path forwarding")
            stopped = client.stop_recording()["data"]
            _require(stopped["recording"] is False and
                     isinstance(stopped["filePath"], str),
                     "recording stop accepted with path")
            _require([item["op"] for item in peer.requests] ==
                     ["get_state", "invoke_cmd", "get_state", "invoke_cmd"],
                     "recording requests submit once")
    for recording_path, force_16_by_9, capture_cursor in (
            (None, False, None),
            ("/tmp/custom.mp4", True, False),
            (None, None, True)):
        with _SelfTestServer() as peer:
            client = Client(port=peer.port)
            result = client.start_recording(
                recording_path, force_16_by_9, capture_cursor)["data"]
            expected = {}
            if force_16_by_9 is not None:
                expected["force16By9"] = force_16_by_9
            if capture_cursor is not None:
                expected["captureCursor"] = capture_cursor
            if recording_path is not None:
                expected["filePath"] = recording_path
            _require(peer.requests[-1]["extra"] == expected and
                     result["filePath"] ==
                     (recording_path or "/tmp/default.mp4"),
                     "recording option forwarding")
    with _SelfTestServer("legacy_recording") as peer:
        _expect_error("protocol", Client(port=peer.port).start_recording)
    with _SelfTestServer("recording_rejected") as peer:
        client = Client(port=peer.port)
        error = _expect_error("server", client.start_recording, "/tmp/rejected.mp4")
        _require(error.details["response"]["data"]["filePath"] == "/tmp/rejected.mp4",
                 "rejected start preserves requested path")
        error = _expect_error("server", client.stop_recording)
        _require(error.details["response"]["data"]["filePath"] == "/tmp/default.mp4" and
                 error.details["response"]["data"]["accepted"] is False,
                 "rejected stop preserves recording path")
    with _SelfTestServer(ui_control=False) as peer:
        _expect_error("precondition", Client(port=peer.port).start_recording)
        _require(len(peer.requests) == 1, "disabled recording not submitted")
    passed.append("recording paths, immediate acceptance, single submission and UI permission")
    for behavior, query_state, query_path, query_source in (
            ("normal", "Idle", "", ""),
            ("recording_history", "Idle", "/tmp/previous.mp4", ""),
            ("normal", "Starting", "/tmp/current.mp4", "Command"),
            ("normal", "Recording", "/tmp/current.mp4", "Command"),
            ("recording_ui", "Recording", "/tmp/current.mp4", "Ui"),
            ("normal", "Stopping", "/tmp/current.mp4", "Command")):
        with _SelfTestServer(behavior, ui_control=False, states=[query_state]) as peer:
            result = Client(port=peer.port).get_recording_state()["data"]
            _require(result["state"] == query_state and result["filePath"] == query_path and
                     result["source"] == query_source, "recording state and path")
            _require([item["op"] for item in peer.requests] == ["invoke_cmd"],
                     "recording query is read-only without UI preflight")
    with _SelfTestServer("legacy_recording", states=["Idle"]) as peer:
        _expect_error("protocol", Client(port=peer.port).get_recording_state)
    query = {"op": "invoke_cmd", "cmd": "TOOL_GET_RECORDING_STATE"}
    _require(contract.read_only(contract.canonicalize(query)), "recording query read-only")
    for extra in (None, 1, "/tmp/video.mp4"):
        contract.canonicalize(dict(query, extra=extra))
    passed.append("recording query: active sources, transition states, idle history and empty path")
    with _SelfTestServer("fragment") as peer:
        client = Client(port=peer.port)
        response = client.request({"op": "get_widget", "target": "音频"})
        _require(response["data"]["echo"]["target"] == "音频", "fragmented UTF-8 response")
    passed.append("fragmented frame and UTF-8 payload")
    with _SelfTestServer() as peer:
        client = Client(port=peer.port)
        response = client.get_scene()
        _require(response["data"]["echo"]["op"] == "get_scene",
                 "scene state request")
        _require([item["op"] for item in peer.requests] == ["get_state", "get_scene"],
                 "scene state capability preflight")
    with _SelfTestServer() as peer:
        client = Client(port=peer.port)
        response = client.set_scene("museum_night")
        _require(response["data"]["echo"]["scene"] == "museum_night", "scene request")
        _require([item["op"] for item in peer.requests] == ["get_state", "set_scene"],
                 "scene capability preflight")
    with _SelfTestServer() as peer:
        client = Client(port=peer.port)
        response = client.set_custom_scene("/tmp/skybox.png")
        _require(response["data"]["echo"]["scene"] == "custom" and
                 response["data"]["echo"]["imagePath"] == "/tmp/skybox.png",
                 "custom scene request")
        _require([item["op"] for item in peer.requests] == ["get_state", "set_scene"],
                 "custom scene capability preflight")
    passed.append("scene query, preset and custom capability preflight and request")
    with _SelfTestServer() as peer:
        client = Client(port=peer.port)
        response = client.set_hand_gesture(
            "right", "pinch", x=0.5, y=0.5,
            depth_meters=0.5, lease_ms=2000)
        _require(response["data"]["echo"]["gesture"] == "pinch",
                 "synthetic hand request")
        _require([item["op"] for item in peer.requests] ==
                 ["get_state", "set_hand_gesture"],
                 "synthetic hand capability preflight")
    passed.append("synthetic hand capability preflight and request")
    with _SelfTestServer(
            states=["running", "releasing", "completed"]) as peer:
        client = Client(port=peer.port)
        response = client.hand_sequence(
            hand_sequence["tracks"], wait=True)
        _require(response["data"]["state"] == "completed",
                 "hand sequence wait completed")
        _require(
            sum(item["op"] == "inject_hand_sequence"
                for item in peer.requests) == 1,
            "single hand sequence submission")
        _require(
            all(item["op"] in (
                "get_state", "inject_hand_sequence", "get_hand_action")
                for item in peer.requests),
            "hand sequence uses its own action query")
    passed.append("hand sequence submit once and poll to completion")
    with _SelfTestServer("fragment") as peer:
        response = Client(port=peer.port).hand_sequence(joint_sequence["tracks"])
        _require(response["data"]["echo"]["tracks"] == joint_sequence["tracks"],
                 "joint coordinates and x/y/z/w rotations survive TCP")
    with _SelfTestServer("no_joints") as peer:
        client = Client(port=peer.port)
        _expect_error("precondition", client.hand_sequence, joint_sequence["tracks"])
        _require([item["op"] for item in peer.requests] == ["get_state"],
                 "old server never receives custom joint write")
        client.hand_sequence(hand_sequence["tracks"])
    passed.append("joint capability prevents silent downgrade; template requests remain compatible")
    gaze = {"keyframes": [
        {"atMs": 0, "x": 0.3, "y": 0.4, "depthMeters": 2.0},
        {"atMs": 800, "x": 0.7, "y": 0.6, "depthMeters": 0.05},
    ]}
    with _SelfTestServer("fragment", states=["running", "releasing", "completed"]) as peer:
        client = Client(port=peer.port)
        response = client.set_gaze(0.25, 0.75, depth_meters=10.0, lease_ms=100)
        _require(response["data"]["echo"]["depthMeters"] == 10.0,
                 "independent gaze depth survives TCP")
        client.release_gaze()
        response = client.hand_sequence(
            joint_sequence["tracks"], wait=True, gaze=gaze)
        _require(response["data"]["state"] == "completed", "gaze hand action wait")
        submissions = [item for item in peer.requests
                       if item["op"] == "inject_hand_sequence"]
        _require(len(submissions) == 1 and submissions[0]["gaze"] == gaze,
                 "gaze and joints share one request")
        _require(submissions[0]["tracks"] == joint_sequence["tracks"],
                 "gaze leaves joint coordinates intact")
        for trajectory in hand_trajectories.values():
            response = client.hand_trajectory(trajectory, gaze=gaze)
            _require(response["data"]["echo"]["gaze"] == gaze,
                     "all trajectory presets accept gaze")
    passed.append("gaze set/release, joint sequence polling and all trajectory presets over TCP")
    with _SelfTestServer("fragment") as peer:
        client = Client(port=peer.port)
        response = client.hand_sequence(
            hand_sequence["tracks"], gaze_follow="index_tip")
        _require(response["data"]["echo"]["gazeFollow"] == "index_tip",
                 "sequence preserves gazeFollow")
        response = client.hand_trajectory(
            hand_trajectories["line"], gaze_follow="index_tip")
        _require(response["data"]["echo"]["gazeFollow"] == "index_tip",
                 "trajectory preserves gazeFollow")
    passed.append("single-hand sequence and trajectory preserve index-tip gaze follow")
    with _SelfTestServer("no_gaze") as peer:
        client = Client(port=peer.port)
        _expect_error("precondition", client.set_gaze, 0.5, 0.5)
        _expect_error("precondition", client.release_gaze)
        _expect_error("precondition", client.hand_sequence,
                      hand_sequence["tracks"], gaze=gaze)
        _expect_error("precondition", client.hand_trajectory,
                      hand_trajectories["circle"], gaze=gaze)
        _expect_error("precondition", client.hand_sequence,
                      hand_sequence["tracks"], gaze_follow="index_tip")
        _require(all(item["op"] == "get_state" for item in peer.requests),
                 "old server receives no gaze writes")
        client.hand_sequence(hand_sequence["tracks"])
        client.hand_trajectory(hand_trajectories["line"])
    passed.append("gaze capability blocks silent downgrade while old hand requests remain compatible")
    invalid_gaze = [
        {"op": "set_gaze", "x": True, "y": 0.5},
        {"op": "set_gaze", "x": 0.5},
        {"op": "set_gaze", "x": 0.5, "y": 1.01},
        {"op": "set_gaze", "x": 0.5, "y": 0.5, "depthMeters": 0.049},
        {"op": "set_gaze", "x": 0.5, "y": 0.5, "depthMeters": 10.01},
        {"op": "set_gaze", "x": 0.5, "y": 0.5, "depthMeters": float("nan")},
        {"op": "set_gaze", "x": 0.5, "y": 0.5, "leaseMs": 99},
        {"op": "set_gaze", "x": 0.5, "y": 0.5, "leaseMs": 10001},
        {"op": "set_gaze", "x": 0.5, "y": 0.5, "leaseMs": 100.5},
        {"op": "release_gaze", "x": 0.5},
    ]
    first_gaze = gaze["keyframes"][0]
    for frames in (
            [], [first_gaze] * 129, [dict(first_gaze, atMs=1)],
            [first_gaze, first_gaze], [first_gaze, dict(first_gaze, atMs=801)],
            [dict(first_gaze, depthMeters=float("inf"))],
            [dict(first_gaze, atMs=True)], [dict(first_gaze, hand="left")]):
        invalid_gaze.append(dict(hand_sequence, gaze={"keyframes": frames}))
    invalid_gaze.append({
        "op": "inject_hand_trajectory",
        "trajectory": dict(hand_trajectories["line"], durationMs=60),
        "gaze": gaze})
    sequence_gaze_and_follow = dict(
        hand_sequence, gaze=gaze, gazeFollow="index_tip")
    sequence_two_tracks_follow = dict(
        hand_sequence,
        tracks=[
            {"hand": "left", "keyframes": hand_keyframes},
            {"hand": "right", "keyframes": hand_keyframes},
        ],
        gazeFollow="index_tip",
    )
    trajectory_two_hands_follow = {
        "op": "inject_hand_trajectory",
        "trajectory": hand_trajectories["two_hand_scale"],
        "gazeFollow": "index_tip",
    }
    invalid_gaze.extend([
        sequence_gaze_and_follow,
        dict(hand_sequence, gazeFollow="palm"),
        sequence_two_tracks_follow,
        trajectory_two_hands_follow,
    ])
    schema_cross_field_invalid = [
        ("handSequenceRequest", sequence_gaze_and_follow),
        ("handSequenceRequest", sequence_two_tracks_follow),
        ("handTrajectoryRequest", trajectory_two_hands_follow),
    ]
    for schema_name, request in schema_cross_field_invalid:
        schema_request = dict(request, version=1, requestId="schema-cross-field")
        _expect_error(
            "validation", contract.validate, schema_request,
            contract.schema["$defs"][schema_name])
        _expect_error(
            "validation", contract.validate, schema_request, contract.schema)
    passed.append("gaze cross-field constraints enforced by branch and root schemas")
    with _SelfTestServer() as peer:
        client = Client(port=peer.port)
        for request in invalid_gaze:
            _expect_error("validation", client.request, request)
        _require(not peer.requests, "invalid gaze never reaches transport")
        fixed = {"keyframes": [first_gaze]}
        client.hand_sequence(hand_sequence["tracks"], gaze=fixed)
        client.hand_trajectory(
            dict(hand_trajectories["spiral"], durationMs=60.0), gaze=fixed)
    passed.append("gaze finite bounds, lease limits and timeline validation before TCP")
    with _SelfTestServer(
            states=["running", "releasing", "completed"]) as peer:
        client = Client(port=peer.port)
        response = client.hand_trajectory(
            hand_trajectories["circle"], wait=True)
        _require(response["data"]["state"] == "completed",
                 "hand trajectory wait completed")
        _require(
            sum(item["op"] == "inject_hand_trajectory"
                for item in peer.requests) == 1,
            "single hand trajectory submission")
        _require(
            all(item["op"] in (
                "get_state", "inject_hand_trajectory", "get_hand_action")
                for item in peer.requests),
            "hand trajectory uses hand action query")
    passed.append("hand trajectory presets submit once and poll to completion")
    for behavior, kind in (("truncate", "transport"), ("oversized", "protocol"),
                           ("wrong_id", "protocol"), ("wrong_version", "protocol"),
                           ("mirror", "protocol"), ("bad_json", "protocol"),
                           ("bad_utf8", "protocol"), ("stall", "transport"),
                           ("slow_header", "transport")):
        with _SelfTestServer(behavior) as peer:
            client = Client(port=peer.port, timeout=0.07)
            _expect_error(kind, client.get_state)
            _require(len(peer.requests) == 1, "no retry after " + behavior)
        passed.append(behavior)
    for enabled, supported in ((False, True), (True, False)):
        with _SelfTestServer(ui_control=enabled, supported=supported) as peer:
            client = Client(port=peer.port)
            _expect_error("precondition", client.request, tap)
            _require([item["op"] for item in peer.requests] == ["get_state"], "preflight prevents write")
    passed.append("UI permission and capability preflight")
    with _SelfTestServer(states=["aiming", "pressed", "dragging", "holding_after_move", "completed"]) as peer:
        client = Client(port=peer.port)
        response = client.drag("controller", "right", path, wait=True)
        _require(response["data"]["state"] == "completed", "wait completed")
        _require(sum(item["op"] == "inject_guest_drag" for item in peer.requests) == 1, "single drag")
    passed.append("drag submit once and poll to completion")
    for behavior, states, kind in (("normal", ["failed"], "action_failed"),
                                    ("normal", ["dragging"], "wait_timeout"),
                                    ("unknown_action", None, "server")):
        with _SelfTestServer(behavior, states=states) as peer:
            client = Client(port=peer.port)
            error = _expect_error(kind, client.wait_action, 41, timeout=0.12)
            _require(error.details["actionId"] == 41, "preserve actionId on wait failure")
            _require(all(item["op"] in ("get_state", "get_input_action") for item in peer.requests),
                     "waiting never submits input")
        passed.append(kind)
    with _SelfTestServer("lost_input") as peer:
        client = Client(port=peer.port)
        error = _expect_error("transport", client.request, tap)
        _require(error.details["outcomeUnknown"] is True, "lost submission response is uncertain")
        _require([item["op"] for item in peer.requests] == ["get_state", "inject_guest_tap"], "no resubmit")
    passed.append("lost write response preserves uncertainty without retry")
    return {"ok": True, "data": {"checks": passed, "count": len(passed), "emulatorContacted": False}}


class JsonArgumentParser(argparse.ArgumentParser):
    def error(self, message):
        raise ClientError("validation", message)


def build_parser():
    parser = JsonArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int)
    parser.add_argument("--timeout", type=float, default=5.0, help="seconds per exchange, including preflight")
    commands = parser.add_subparsers(dest="command", required=True)
    command_help = {
        "state": "query complete Test Server state",
        "capabilities": "list runtime capabilities and UI-control status",
        "hand-catalog": "list raw and semantic hand input operations",
        "self-test": "run local client transport checks without an emulator",
        "release-gaze": "release standalone synthetic gaze control",
        "graphics-level": "query current graphics level (low/medium/high/custom)",
        "scene-state": "query the current virtual scene",
        "call": "send a canonical protocol request",
        "validate": "validate a request locally without sending it",
        "check-contract": "compare the client contract with server source",
        "widget": "query a Qt widget or action by object name",
        "mode": "set interaction mode",
        "scene": "switch the virtual scene",
        "set-graphics-level": "set graphics level (low/medium/high)",
        "screenshot": "capture a PNG and return its absolute host file path",
        "recording": "start, stop or query MP4 recording",
        "hand": "set or release a synthetic hand gesture",
        "gaze": "set a standalone synthetic gaze target",
        "hand-sequence": "inject a synthetic hand keyframe sequence",
        "hand-trajectory": "inject a generated synthetic hand trajectory",
        "hand-action": "query or wait for a synthetic hand action",
        "run-hand-action": "compile and run a semantic agent hand action",
        "tap": "inject a guest tap",
        "drag": "inject a guest drag",
        "action": "query or wait for a guest pointer action",
        "probe": "run a supported Test Server probe",
    }

    def add_command(name):
        return commands.add_parser(
            name, help=command_help[name], description=command_help[name])

    for command in ("state", "capabilities", "hand-catalog", "self-test",
                    "release-gaze", "graphics-level", "scene-state"):
        add_command(command)
    for command in ("call", "validate"):
        item = add_command(command)
        item.add_argument("request", help="JSON, @file or - for stdin")
    item = add_command("check-contract")
    item.add_argument("--source-dir")
    item = add_command("widget")
    item.add_argument("target")
    item.add_argument("--scope")
    item.add_argument("--class-name")
    item = add_command("mode")
    item.add_argument("mode", choices=["controller_left", "controller_right", "eye_hand"])
    item = add_command("scene")
    item.add_argument("scene", choices=[
        "bedroom_day", "bedroom_night", "livingroom_day",
        "livingroom_night", "museum_day", "museum_night", "custom",
    ])
    item.add_argument("--image-path")
    item = add_command("set-graphics-level")
    item.add_argument("level", choices=["low", "medium", "high"])
    item = add_command("screenshot")
    item.add_argument("--file-path", help="absolute host PNG file path")
    item.add_argument("--force-16-by-9", action=argparse.BooleanOptionalAction,
                      default=None, help="override 16:9 for this screenshot")
    item = add_command("recording")
    recording_commands = item.add_subparsers(dest="recording_action", required=True)
    start = recording_commands.add_parser("start")
    start.add_argument("--file-path", help="absolute host MP4 file path")
    start.add_argument("--force-16-by-9",
                       action=argparse.BooleanOptionalAction, default=None,
                       help="set the shared 16:9 capture mode")
    start.add_argument("--capture-cursor",
                       action=argparse.BooleanOptionalAction, default=None,
                       help="set whether recordings include the mouse cursor")
    recording_commands.add_parser("stop")
    recording_commands.add_parser("status")
    item = add_command("hand")
    item.add_argument("hand", choices=["left", "right"])
    item.add_argument("gesture", choices=["open", "pinch", "release"])
    item.add_argument("--x", type=float)
    item.add_argument("--y", type=float)
    item.add_argument("--depth-meters", type=float)
    item.add_argument("--lease-ms", type=int)
    item = add_command("gaze")
    item.add_argument("--x", type=float, required=True)
    item.add_argument("--y", type=float, required=True)
    item.add_argument("--depth-meters", type=float, default=2.0)
    item.add_argument("--lease-ms", type=int, default=2000)
    item = add_command("hand-sequence")
    item.add_argument("--tracks", required=True,
                      help="JSON array, @file or -")
    item.add_argument("--wait", action="store_true")
    item.add_argument("--wait-timeout", type=float, default=40.0)
    item.add_argument("--gaze", help="gaze object with keyframes: JSON, @file or -")
    item.add_argument("--gaze-follow", choices=["index_tip"])
    item = add_command("hand-trajectory")
    item.add_argument("--trajectory", required=True,
                      help="JSON object, @file or -")
    item.add_argument("--wait", action="store_true")
    item.add_argument("--wait-timeout", type=float, default=40.0)
    item.add_argument("--gaze", help="gaze object with keyframes: JSON, @file or -")
    item.add_argument("--gaze-follow", choices=["index_tip"])
    item = add_command("hand-action")
    item.add_argument("--id", type=int)
    item.add_argument("--wait", action="store_true")
    item.add_argument("--wait-timeout", type=float, default=40.0)
    item = add_command("run-hand-action")
    item.add_argument("--action", required=True,
                       help="semantic action JSON object, @file or -")
    item.add_argument("--mode-policy",
                      choices=["require_current", "ensure_eye_hand"])
    item.add_argument("--wait", action="store_true")
    item.add_argument("--wait-timeout", type=float, default=40.0)
    for command in ("tap", "drag", "action"):
        item = add_command(command)
        item.add_argument("--wait", action="store_true")
        item.add_argument("--wait-timeout", type=float, default=20.0)
        if command == "action":
            item.add_argument("--id", type=int)
            continue
        item.add_argument("--source", required=True, choices=["controller", "eye_hand"])
        item.add_argument("--hand", required=True, choices=["left", "right"])
        if command == "tap":
            item.add_argument("--x", type=float, required=True)
            item.add_argument("--y", type=float, required=True)
            item.add_argument("--hold-ms", type=int, default=80)
        else:
            item.add_argument("--path", required=True, help="JSON array, @file or -")
            item.add_argument("--hold-before-ms", type=int, default=80)
            item.add_argument("--hold-after-ms", type=int, default=80)
    item = add_command("probe")
    item.add_argument("capability")
    item.add_argument("action")
    item.add_argument("--expected", choices=["true", "false"])
    item.add_argument("--max-duration-ms", type=int)
    return parser


def run_cli(args):
    if args.command == "validate":
        canonical = Contract().canonicalize(read_json_argument(args.request))
        return {"ok": True, "data": {"request": canonical}}
    if args.command == "check-contract":
        return check_contract(args.source_dir)
    if args.command == "self-test":
        return self_test()
    client = Client(args.host, args.port, args.timeout)
    if args.command == "call":
        return client.request(read_json_argument(args.request))
    if args.command in ("state", "capabilities"):
        response = client.get_state()
        if args.command == "capabilities":
            return {"ok": True, "data": {
                "capabilities": response["data"].get("capabilities"),
                "uiControlEnabled": response["data"].get("uiControlEnabled")}}
        return response
    if args.command == "hand-catalog":
        return client.hand_catalog()
    if args.command == "widget":
        request = {"op": "get_widget", "target": args.target}
        if args.scope is not None:
            request["scopeObjectName"] = args.scope
        if args.class_name is not None:
            request["className"] = args.class_name
        return client.request(request)
    if args.command == "mode":
        return client.set_mode(args.mode)
    if args.command == "scene":
        return client.set_scene(args.scene, args.image_path)
    if args.command == "scene-state":
        return client.get_scene()
    if args.command == "graphics-level":
        return client.get_graphics_level()
    if args.command == "set-graphics-level":
        return client.set_graphics_level(args.level)
    if args.command == "screenshot":
        return client.capture_screenshot(args.file_path, args.force_16_by_9)
    if args.command == "recording":
        if args.recording_action == "start":
            return client.start_recording(args.file_path,
                                          args.force_16_by_9,
                                          args.capture_cursor)
        if args.recording_action == "status":
            return client.get_recording_state()
        return client.stop_recording()
    if args.command == "gaze":
        return client.set_gaze(
            args.x, args.y, args.depth_meters, args.lease_ms)
    if args.command == "release-gaze":
        return client.release_gaze()
    if args.command == "hand":
        return client.set_hand_gesture(
            args.hand, args.gesture, args.x, args.y,
            args.depth_meters, args.lease_ms)
    if args.command == "hand-sequence":
        return client.hand_sequence(
            read_json_argument(args.tracks), args.wait, args.wait_timeout,
            read_json_argument(args.gaze) if args.gaze is not None else None,
            args.gaze_follow)
    if args.command == "hand-trajectory":
        return client.hand_trajectory(
            read_json_argument(args.trajectory), args.wait,
            args.wait_timeout,
            read_json_argument(args.gaze) if args.gaze is not None else None,
            args.gaze_follow)
    if args.command == "run-hand-action":
        return client.run_hand_action(
            read_json_argument(args.action), args.mode_policy, args.wait,
            args.wait_timeout)
    if args.command == "hand-action":
        if args.wait:
            if args.id is None:
                raise ClientError(
                    "validation", "--wait requires --id; never wait on "
                    "another client's latest hand action")
            return client.wait_hand_action(args.id, args.wait_timeout)
        request = {"op": "get_hand_action"}
        if args.id is not None:
            request["actionId"] = args.id
        return client.request(request)
    if args.command == "tap":
        return client.tap(args.source, args.hand, args.x, args.y, args.hold_ms,
                          args.wait, args.wait_timeout)
    if args.command == "drag":
        return client.drag(args.source, args.hand, read_json_argument(args.path),
                           args.hold_before_ms, args.hold_after_ms, args.wait, args.wait_timeout)
    if args.command == "action":
        if args.wait:
            if args.id is None:
                raise ClientError("validation", "--wait requires --id; never wait on another client's latest action")
            return client.wait_action(args.id, args.wait_timeout)
        request = {"op": "get_input_action"}
        if args.id is not None:
            request["actionId"] = args.id
        return client.request(request)
    request = {"op": "run_probe", "capability": args.capability, "action": args.action}
    if args.expected is not None:
        request["expected"] = args.expected == "true"
    if args.max_duration_ms is not None:
        request["maxDurationMs"] = args.max_duration_ms
    return client.request(request)


def main():
    try:
        result = run_cli(build_parser().parse_args())
        code = 0
    except ClientError as exc:
        result, code = exc.as_json(), EXIT_CODES[exc.kind]
    except (OSError, ValueError) as exc:
        result, code = ClientError("validation", str(exc)).as_json(), 2
    except KeyboardInterrupt:
        result = ClientError("interrupted", "Interrupted; a submitted action is not cancelled",
                             outcomeUnknown=True).as_json()
        code = 130
    print(json.dumps(result, ensure_ascii=True, allow_nan=False, separators=(",", ":")))
    return code


if __name__ == "__main__":
    sys.exit(main())
