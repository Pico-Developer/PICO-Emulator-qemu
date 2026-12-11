#!/usr/bin/env python3
"""Validate or replay a portable hand-timeline-plan/1 with Python 3.9+."""

import argparse
import copy
import hashlib
import json
import os
from pathlib import Path
import sys
import time
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from client import Client, ClientError, Contract, EXIT_CODES, load_json, positive_seconds


def encode(value):
    return json.dumps(value, ensure_ascii=False, allow_nan=False,
                      separators=(",", ":")).encode("utf-8")


def validate_plan(plan, contract):
    """Validate the file, including rules that span append boundaries."""
    contract.validate(plan, {
        "type": "object", "additionalProperties": False,
        "required": ["format", "tracks"],
        "properties": {
            "format": {"const": "hand-timeline-plan/1"},
            "title": {"type": "string"},
            "description": {"type": "string"},
            "poses": {"type": "object"},
            "tracks": {"type": "array", "minItems": 1, "maxItems": 2},
            "playbackRate": {"type": "number", "minimum": 0.1, "maximum": 4},
            "checks": {"$ref": "#/$defs/handPlanChecks"},
            "recordDiagnostics": {"type": "boolean"},
        },
    })
    limits = contract.schema["x-handAuthoring"]
    poses = plan.get("poses", {})
    if len(poses) > limits["poseMaxEntries"]:
        raise ClientError("validation", "Too many poses in plan")
    for name, pose in poses.items():
        contract.validate(name, {"type": "string", "minLength": 1, "maxLength": 128})
        contract.validate(pose, {
            "type": "object", "additionalProperties": False, "required": ["joints"],
            "properties": {"joints": {"$ref": "#/$defs/handJoints"},
                           "hand": {"$ref": "#/$defs/hand"}},
        }, "$.poses." + name)
        contract.canonicalize(dict(pose, op="hand_pose/put", poseId=name))
    track_schema = copy.deepcopy(contract.schema["$defs"]["handTrack"])
    track_schema["properties"]["keyframes"]["maxItems"] = limits["timelineMaxKeyframesPerHand"]
    for track in plan["tracks"]:
        contract.validate(track, track_schema, "$.tracks")
        frames = track["keyframes"]
        if (frames[0]["atMs"] != 0 or frames[0].get("gesture") not in ("open", "pinch")
                or frames[-1].get("gesture") != "release"):
            raise ClientError("validation", "Each track must start at 0 with open/pinch and end in release")
        for frame in frames:
            if "poseId" in frame and frame["poseId"] not in poses:
                raise ClientError("validation", "Unresolved poseId", poseId=frame["poseId"])
        reference = track.get("skeletonConstraint", {}).get("referencePoseId")
        if reference is not None and (
                reference not in poses or poses[reference].get("hand") != track["hand"]):
            raise ClientError("validation", "Skeleton reference must exist and be tagged with the track hand")
    contract.validate_hand_authoring({"op": "hand_timeline/append", "tracks": plan["tracks"]})
    duration = max(track["keyframes"][-1]["atMs"] for track in plan["tracks"])
    minimum = contract.schema["$defs"]["handTrack"]["properties"]["keyframes"]["x-minDurationMs"]
    if duration < minimum:
        raise ClientError("validation", "Timeline duration is too short")
    if sum(len(track["keyframes"]) for track in plan["tracks"]) > limits["timelineMaxTotalKeyframes"]:
        raise ClientError("validation", "Too many timeline keyframes")
    contract.canonicalize(commit_request(plan, "offline", True))
    return duration


def materialize(plan, run_id):
    """Give this invocation its own pose names; never overwrite shared poses."""
    result = copy.deepcopy(plan)
    mapping = {name: "replay-" + run_id + "-" + str(index)
               for index, name in enumerate(result.get("poses", {}))}
    result["poses"] = {mapping[name]: value for name, value in result.get("poses", {}).items()}
    for track in result["tracks"]:
        for frame in track["keyframes"]:
            if "poseId" in frame:
                frame["poseId"] = mapping[frame["poseId"]]
        constraint = track.get("skeletonConstraint")
        if constraint:
            constraint["referencePoseId"] = mapping[constraint["referencePoseId"]]
    return result, mapping


def append_chunks(plan, timeline_id, contract):
    """Split by both per-hand frame count and actual compact UTF-8 bytes."""
    maximum = contract.schema["x-handAuthoring"]["timelineAppendMaxKeyframesPerHand"]
    for track in plan["tracks"]:
        offset = 0
        frames = track["keyframes"]
        while offset < len(frames):
            chunk = {"hand": track["hand"], "keyframes": []}
            if offset == 0 and "skeletonConstraint" in track:
                chunk["skeletonConstraint"] = track["skeletonConstraint"]
            request = {"op": "hand_timeline/append", "version": 1,
                       "requestId": uuid.uuid4().hex, "timelineId": timeline_id,
                       "tracks": [chunk]}
            while offset < len(frames) and len(chunk["keyframes"]) < maximum:
                chunk["keyframes"].append(frames[offset])
                if len(encode(request)) > contract.transport["maxRequestBytes"]:
                    chunk["keyframes"].pop()
                    break
                offset += 1
            if not chunk["keyframes"]:
                raise ClientError("validation", "One keyframe exceeds the request byte limit")
            yield contract.canonicalize(request)


def commit_request(plan, timeline_id, dry_run):
    request = {"op": "hand_timeline/commit", "timelineId": timeline_id,
               "dryRun": dry_run, "checks": plan.get("checks", {"policy": "warn"})}
    if not dry_run and plan.get("recordDiagnostics"):
        request["recordDiagnostics"] = True
    return request


def required_capabilities(plan, contract):
    required = {"spatial_hand_input_v1", "hand_plan_checks_v1", "hand_pose_preview_v1"}
    request = {"op": "hand_timeline/append", "tracks": plan["tracks"]}
    for key in ("playbackRate", "recordDiagnostics"):
        if key in plan:
            request[key] = plan[key]
    required.update(contract.hand_capabilities(request))
    if plan.get("poses"):
        required.update(("hand_pose_reference_v1", "hand_joint_keyframes_v1"))
    if any("joints" in frame or "poseId" in frame
           for track in plan["tracks"] for frame in track["keyframes"]):
        required.add("hand_joint_keyframes_v1")
    return required


class Journal:
    """Append and fsync before writes; an existing journal is never replaced."""

    def __init__(self, path):
        self.path = str(Path(path).resolve())
        self.file = open(self.path, "x", encoding="utf-8")

    def write(self, event, **fields):
        self.file.write(json.dumps(dict(event=event, time=time.time(), **fields),
                                   ensure_ascii=False, allow_nan=False) + "\n")
        self.file.flush()
        os.fsync(self.file.fileno())

    def close(self):
        self.file.close()


class Replay:
    def __init__(self, client, journal, plan, allow_warnings=False):
        self.client = client
        self.contract = client.contract
        self.journal = journal
        self.plan = plan
        self.allow_warnings = allow_warnings
        self.action_id = None
        self.timeline_id = None
        self.pending_request = None

    def send(self, request):
        canonical = self.contract.canonicalize(request)
        self.journal.write("request", request=canonical)
        self.pending_request = canonical
        response = self.client.request(canonical)
        if canonical["op"] == "hand_timeline/commit" and not canonical.get("dryRun"):
            # Keep the received id in memory even if writing the response log fails.
            self.action_id = response.get("data", {}).get("actionId")
        self.journal.write("response", response=response)
        self.pending_request = None
        return response["data"]

    def preflight(self, play):
        state = self.send({"op": "get_state"})
        capabilities = state.get("capabilities", {})
        if (not isinstance(capabilities, dict)
                or type(capabilities.get("schemaVersion")) is not int
                or capabilities["schemaVersion"] != 1):
            raise ClientError("precondition", "Missing capability manifest")
        for name in sorted(required_capabilities(self.plan, self.contract)):
            descriptor = capabilities.get(name, {})
            if (not isinstance(descriptor, dict) or descriptor.get("supported") is not True
                    or type(descriptor.get("version")) is not int or descriptor["version"] != 1):
                raise ClientError("precondition", "Required capability unavailable", capability=name)
        if state.get("uiControlEnabled") is not True:
            raise ClientError("precondition", "Uploading a plan requires UI control")
        if play:
            if state.get("interaction", {}).get("mode") != "eye_hand":
                raise ClientError("precondition", "Select eye_hand before replay")
            for field in ("handInput", "gazeInput", "inputAction"):
                if state.get(field, {}).get("active") is not False:
                    raise ClientError("precondition", "Input is active or idle state is unavailable", field=field)
            hmd = capabilities.get("hmd_pose_control_v1", {})
            if hmd.get("supported") is True and hmd.get("version") == 1:
                if self.send({"op": "get_hmd_action"}).get("stage") not in (
                        "idle", "completed", "stopped", "failed"):
                    raise ClientError("precondition", "HMD action is active or unknown")
        return state

    def cleanup_cache(self):
        # Only after a known successful dry-run or completed action.
        errors = []
        requests = [{"op": "hand_pose/delete", "poseId": name} for name in self.plan.get("poses", {})]
        if self.timeline_id is not None:
            requests.insert(0, {"op": "hand_timeline/discard", "timelineId": self.timeline_id})
        for request in requests:
            try:
                self.send(request)
            except (ClientError, OSError) as exc:
                errors.append(str(exc))
        return errors

    def run(self, play, wait_timeout=None):
        duration = validate_plan(self.plan, self.contract)
        self.preflight(play)
        for name, pose in self.plan.get("poses", {}).items():
            self.send(dict(pose, op="hand_pose/put", poseId=name))
        create = {"op": "hand_timeline/create"}
        if "playbackRate" in self.plan:
            create["playbackRate"] = self.plan["playbackRate"]
        created = self.send(create)
        self.timeline_id = created.get("timelineId")
        if not isinstance(self.timeline_id, str) or not self.timeline_id:
            raise ClientError("protocol", "Create returned no timelineId", outcomeUnknown=True)
        for request in append_chunks(self.plan, self.timeline_id, self.contract):
            self.send(request)
        preview = self.send(commit_request(self.plan, self.timeline_id, True))
        if (preview.get("accepted") is not False or preview.get("dispatchScope") != "none"
                or preview.get("dryRun") is not True or "actionId" in preview):
            raise ClientError("protocol", "Unexpected dry-run response; do not replay", outcomeUnknown=True)
        if preview.get("valid") is not True:
            raise ClientError("validation", "Dry-run rejected the plan", preview=preview)
        checks = preview.get("checks")
        if (not isinstance(checks, dict) or type(checks.get("issueCount")) is not int
                or checks["issueCount"] < 0):
            raise ClientError("protocol", "Dry-run returned no quality check summary")
        if not play:
            return {"ok": True, "mode": "dry-run", "preview": preview,
                    "cacheCleanupErrors": self.cleanup_cache(), "guestResultAvailable": False}
        if checks["issueCount"] and not self.allow_warnings:
            raise ClientError("precondition", "Review dry-run issues before using --allow-warnings", preview=preview)
        self.preflight(True)
        submitted = self.send(commit_request(self.plan, self.timeline_id, False))
        try:
            self.contract.validate(self.action_id, self.contract.schema["$defs"]["actionId"])
            if submitted.get("accepted") is not True:
                raise ClientError("protocol", "Commit did not report accepted=true")
        except ClientError as exc:
            raise ClientError("protocol", "Commit result unknown; do not resubmit",
                              response=submitted, outcomeUnknown=True) from exc
        timeout = wait_timeout if wait_timeout is not None else duration / self.plan.get("playbackRate", 1) / 1000 + 10
        self.journal.write("waiting", actionId=self.action_id, timeout=timeout)
        try:
            final = self.client.wait_hand_action(self.action_id, timeout=timeout)
        except ClientError as exc:
            self.journal.write("wait_error", result=exc.as_json(), actionId=self.action_id)
            if exc.kind == "action_failed":
                # Observe failed cleanup without stopping or changing any input.
                try:
                    state = self.send({"op": "get_state"})
                    exc.details["releaseObserved"] = (
                        state.get("handInput", {}).get("active") is False
                        and state.get("gazeInput", {}).get("active") is False)
                except ClientError as query_error:
                    exc.details["releaseQueryError"] = query_error.as_json()
            raise
        self.journal.write("terminal", response=final)
        state = self.send({"op": "get_state"})
        if (final["data"].get("cleanupErrors")
                or state.get("handInput", {}).get("active") is not False
                or state.get("gazeInput", {}).get("active") is not False):
            raise ClientError("action_failed", "Hand/gaze release not confirmed", state=state)
        return {"ok": True, "mode": "play", "actionId": self.action_id,
                "preview": preview, "terminal": final["data"], "releaseConfirmed": True,
                "cacheCleanupErrors": self.cleanup_cache(), "guestResultAvailable": False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("validate", "dry-run", "play"))
    parser.add_argument("plan", type=Path)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int)
    parser.add_argument("--timeout", type=float, default=5)
    parser.add_argument("--wait-timeout", type=float)
    parser.add_argument("--journal", help="New JSONL file, required for online modes")
    parser.add_argument("--allow-warnings", action="store_true")
    args = parser.parse_args()
    journal = None
    replay = None
    try:
        if args.wait_timeout is not None:
            positive_seconds(args.wait_timeout, "wait timeout")
        content = args.plan.read_bytes()
        plan = load_json(content.decode("utf-8-sig"))
        contract = Contract()
        duration = validate_plan(plan, contract)
        materialized, mapping = materialize(plan, uuid.uuid4().hex)
        # No sockets in validate. Re-check sizes using the actual id once online.
        chunks = list(append_chunks(materialized, "offline-" + "0" * 32, contract))
        if args.mode == "validate":
            result = {"ok": True, "mode": "validate", "durationMs": duration,
                      "keyframeCount": sum(len(t["keyframes"]) for t in plan["tracks"]),
                      "estimatedAppendRequests": len(chunks),
                      "requiredCapabilities": sorted(required_capabilities(plan, contract)),
                      "guestResultAvailable": False}
        else:
            if not args.journal:
                raise ClientError("validation", "--journal is required for dry-run/play")
            journal = Journal(args.journal)
            client = Client(args.host, args.port, args.timeout)
            journal.write("start", mode=args.mode, plan=str(args.plan.resolve()),
                          sha256=hashlib.sha256(content).hexdigest(), poseIds=mapping,
                          host=client.host, port=client.port)
            replay = Replay(client, journal, materialized, args.allow_warnings)
            result = replay.run(args.mode == "play", args.wait_timeout)
            result["journal"] = journal.path
            journal.write("result", result=result)
        print(json.dumps(result, ensure_ascii=False, indent=2))
        return 0
    except (ClientError, OSError, UnicodeError, KeyboardInterrupt) as exc:
        if not isinstance(exc, ClientError):
            kind = "interrupted" if isinstance(exc, KeyboardInterrupt) else "validation"
            uncertain = bool(replay and replay.pending_request
                             and not replay.contract.read_only(replay.pending_request))
            exc = ClientError(kind, str(exc) or "Interrupted; input is not cancelled",
                              outcomeUnknown=uncertain)
        result = exc.as_json()
        if replay:
            result.update(actionId=replay.action_id, timelineId=replay.timeline_id)
            if replay.pending_request:
                result["pendingRequest"] = {
                    key: replay.pending_request[key] for key in ("op", "requestId")}
        if journal:
            result["journal"] = journal.path
            try:
                journal.write("error", result=result)
            except OSError:
                pass
        print(json.dumps(result, ensure_ascii=False, indent=2), file=sys.stderr)
        return EXIT_CODES.get(exc.kind, 1)
    finally:
        if journal:
            journal.close()


if __name__ == "__main__":
    sys.exit(main())
