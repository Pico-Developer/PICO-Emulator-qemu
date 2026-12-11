#!/usr/bin/env python3
"""Offline regression checks for replay orchestration; never contacts AEMU."""

import copy
import json
import os
from pathlib import Path
import socketserver
import struct
import subprocess
import sys
import tempfile
import threading
import unittest

from replay_hand_plan import (
    ClientError, Contract, Journal, Replay, append_chunks, encode,
    materialize, required_capabilities, validate_plan,
)


ROOT = Path(__file__).resolve().parents[1]


def template_plan(count=3):
    frames = [{"atMs": index * 40, "x": 0.5, "y": 0.5, "depthMeters": 0.6,
               "gesture": "release" if index == count - 1 else "open"}
              for index in range(count)]
    return {"format": "hand-timeline-plan/1",
            "tracks": [{"hand": "right", "keyframes": frames}]}


def custom_plan(count=3):
    plan = template_plan(count)
    source = json.loads((ROOT / "references/joint-sequence.json").read_text())
    pose = {"hand": "right", "joints": copy.deepcopy(source["tracks"][0]["keyframes"][0]["joints"])}
    plan["poses"] = {"弯曲的手型": pose}
    for frame in plan["tracks"][0]["keyframes"]:
        frame["poseId"] = "弯曲的手型"
    return plan


class MemoryJournal:
    def __init__(self):
        self.events = []

    def write(self, event, **fields):
        self.events.append(dict(event=event, **copy.deepcopy(fields)))


class FakeClient:
    def __init__(self, plan):
        self.contract = Contract()
        capabilities = {name: {"supported": True, "version": 1}
                        for name in required_capabilities(plan, self.contract)}
        capabilities.update(schemaVersion=1, hmd_pose_control_v1={"supported": True, "version": 1})
        self.state = {"uiControlEnabled": True, "capabilities": capabilities,
                      "interaction": {"mode": "eye_hand"}, "handInput": {"active": False},
                      "gazeInput": {"active": False}, "inputAction": {"active": False}}
        self.preview = {"dryRun": True, "valid": True, "accepted": False,
                        "dispatchScope": "none", "checks": {"issueCount": 0}}
        self.requests = []
        self.failure = None
        self.wait_failure = None
        self.missing_action_id = False
        self.cleanup_errors = []
        self.stage = "idle"
        self.waits = []

    def request(self, request):
        value = self.contract.canonicalize(request)
        self.requests.append(copy.deepcopy(value))
        operation = value["op"]
        data = {"accepted": True}
        if operation == "get_state":
            data = copy.deepcopy(self.state)
        elif operation == "get_hmd_action":
            data = {"stage": self.stage}
        elif operation == "hand_timeline/create":
            data["timelineId"] = "timeline-123"
        elif operation == "get_hand_action":
            data = {"actionId": value["actionId"], "state": "completed"}
        elif operation == "hand_timeline/commit":
            if value["dryRun"]:
                data = copy.deepcopy(self.preview)
            elif self.failure:
                raise self.failure
            elif not self.missing_action_id:
                data.update(actionId=17, state="running")
        return {"protocolVersion": 1, "requestId": value["requestId"],
                "ok": True, "data": data, "result": data}

    def wait_hand_action(self, action_id, timeout):
        self.waits.append((action_id, timeout))
        if self.wait_failure:
            raise self.wait_failure
        return {"data": {"actionId": action_id, "state": "completed",
                         "cleanupErrors": self.cleanup_errors}}

    def writes(self):
        return [value for value in self.requests if not self.contract.read_only(value)]

    def commits(self):
        return [value for value in self.requests if value["op"] == "hand_timeline/commit"
                and not value["dryRun"]]


class PlanTests(unittest.TestCase):
    def setUp(self):
        self.contract = Contract()

    def test_examples_are_self_contained_and_valid(self):
        for path in sorted((ROOT / "references").glob("*.plan.json")):
            with self.subTest(path=path.name):
                plan = json.loads(path.read_text())
                validate_plan(plan, self.contract)
                translated, _ = materialize(plan, "e" * 32)
                validate_plan(translated, self.contract)
                self.assertTrue(list(append_chunks(translated, "timeline-123", self.contract)))

    def test_cross_chunk_order_and_release_are_validated(self):
        plan = template_plan(130)
        validate_plan(plan, self.contract)
        plan["tracks"][0]["keyframes"][64]["atMs"] = 0
        with self.assertRaises(ClientError):
            validate_plan(plan, self.contract)
        plan = template_plan(130)
        del plan["tracks"][0]["keyframes"][-1]["gesture"]
        with self.assertRaises(ClientError):
            validate_plan(plan, self.contract)

    def test_first_frame_and_duration(self):
        for field, value in (("atMs", 1), ("gesture", "release")):
            plan = template_plan()
            plan["tracks"][0]["keyframes"][0][field] = value
            with self.assertRaises(ClientError):
                validate_plan(plan, self.contract)
        with self.assertRaises(ClientError):
            validate_plan(template_plan(2), self.contract)

    def test_unresolved_reference_and_duplicate_hand(self):
        plan = custom_plan()
        plan["tracks"][0]["keyframes"][1]["poseId"] = "missing"
        with self.assertRaises(ClientError):
            validate_plan(plan, self.contract)
        plan = template_plan()
        plan["tracks"].append(copy.deepcopy(plan["tracks"][0]))
        with self.assertRaises(ClientError):
            validate_plan(plan, self.contract)

    def test_missing_custom_frame_and_pivot_change(self):
        plan = custom_plan()
        del plan["tracks"][0]["keyframes"][1]["poseId"]
        with self.assertRaises(ClientError):
            validate_plan(plan, self.contract)
        plan = custom_plan()
        plan["tracks"][0]["keyframes"][1]["rootTransform"] = {"pivotJoint": 0}
        with self.assertRaises(ClientError):
            validate_plan(plan, self.contract)

    def test_mixed_inline_and_reference(self):
        plan = custom_plan()
        frame = plan["tracks"][0]["keyframes"][1]
        frame["joints"] = copy.deepcopy(plan["poses"][frame.pop("poseId")]["joints"])
        validate_plan(plan, self.contract)

    def test_pose_names_are_not_capability_fields(self):
        plan = custom_plan()
        pose = plan["poses"].pop("弯曲的手型")
        plan["poses"]["rootTransform"] = pose
        for frame in plan["tracks"][0]["keyframes"]:
            frame["poseId"] = "rootTransform"
        self.assertNotIn("hand_root_transform_v1", required_capabilities(plan, self.contract))

    def test_unknown_fields_and_nonfinite_values(self):
        for key, value in (("gaze", {}), ("op", "inject_hand_sequence"), ("context", {})):
            plan = template_plan()
            plan[key] = value
            with self.assertRaises(ClientError):
                validate_plan(plan, self.contract)
        plan = template_plan()
        plan["tracks"][0]["keyframes"][0]["x"] = float("nan")
        with self.assertRaises(ClientError):
            validate_plan(plan, self.contract)

    def test_frame_count_chunking_and_constraint_once(self):
        plan = custom_plan(130)
        plan["tracks"][0]["skeletonConstraint"] = {
            "mode": "fixed_bone_lengths", "referencePoseId": "弯曲的手型"}
        validate_plan(plan, self.contract)
        mapped, ids = materialize(plan, "c" * 32)
        chunks = list(append_chunks(mapped, "timeline-123", self.contract))
        self.assertEqual([len(c["tracks"][0]["keyframes"]) for c in chunks], [64, 64, 2])
        self.assertEqual(chunks[0]["tracks"][0]["skeletonConstraint"]["referencePoseId"],
                         ids["弯曲的手型"])
        self.assertNotIn("skeletonConstraint", chunks[1]["tracks"][0])
        self.assertNotIn("skeletonConstraint", chunks[2]["tracks"][0])
        self.assertEqual(plan["tracks"][0]["keyframes"][0]["poseId"], "弯曲的手型")

    def test_byte_chunking_with_inline_joints(self):
        plan = custom_plan(64)
        for frame in plan["tracks"][0]["keyframes"]:
            frame["joints"] = plan["poses"][frame.pop("poseId")]["joints"]
        chunks = list(append_chunks(plan, "时间线-" + "很长" * 80, self.contract))
        self.assertGreater(len(chunks), 1)
        merged = []
        for chunk in chunks:
            self.assertLessEqual(len(encode(chunk)), self.contract.transport["maxRequestBytes"])
            merged.extend(chunk["tracks"][0]["keyframes"])
        self.assertEqual(merged, plan["tracks"][0]["keyframes"])

    def test_reference_hand_and_frame_limit(self):
        plan = custom_plan()
        plan["poses"]["弯曲的手型"]["hand"] = "left"
        plan["tracks"][0]["skeletonConstraint"] = {
            "mode": "fixed_bone_lengths", "referencePoseId": "弯曲的手型"}
        with self.assertRaises(ClientError):
            validate_plan(plan, self.contract)
        with self.assertRaises(ClientError):
            validate_plan(template_plan(1025), self.contract)

    def test_journal_is_exclusive_and_contains_complete_records(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "run.jsonl"
            journal = Journal(path)
            journal.write("request", requestId="before-send")
            journal.close()
            self.assertEqual(json.loads(path.read_text())["requestId"], "before-send")
            with self.assertRaises(FileExistsError):
                Journal(path)


class ReplayTests(unittest.TestCase):
    def setUp(self):
        self.plan = custom_plan()
        self.client = FakeClient(self.plan)
        self.journal = MemoryJournal()
        self.replay = Replay(self.client, self.journal, self.plan)

    def test_missing_capabilities_fail_before_any_write(self):
        for name in required_capabilities(self.plan, self.client.contract):
            with self.subTest(capability=name):
                client = FakeClient(self.plan)
                client.state["capabilities"][name]["supported"] = False
                with self.assertRaises(ClientError):
                    Replay(client, self.journal, self.plan).run(True)
                self.assertEqual(client.writes(), [])

    def test_missing_optional_features_fail_before_any_write(self):
        self.plan["playbackRate"] = 0.5
        self.plan["recordDiagnostics"] = True
        self.plan["tracks"][0]["keyframes"][0]["rootTransform"] = {"translationMeters": [0, 0, 0]}
        for name in ("hand_playback_rate_v1", "hand_send_diagnostics_v1", "hand_root_transform_v1"):
            client = FakeClient(self.plan)
            del client.state["capabilities"][name]
            with self.assertRaises(ClientError):
                Replay(client, self.journal, self.plan).run(True)
            self.assertEqual(client.writes(), [])

    def test_mode_busy_and_ui_gate_fail_before_writes(self):
        for field in ("handInput", "gazeInput", "inputAction", "interaction", "uiControlEnabled", "hmd"):
            client = FakeClient(self.plan)
            if field in ("handInput", "gazeInput", "inputAction"):
                client.state[field]["active"] = True
            elif field == "interaction":
                client.state[field]["mode"] = "controller"
            elif field == "hmd":
                client.stage = "running"
            else:
                client.state[field] = False
            with self.assertRaises(ClientError):
                Replay(client, self.journal, self.plan).run(True)
            self.assertEqual(client.writes(), [])

    def test_dry_run_has_no_input_and_cleans_only_owned_cache(self):
        self.client.state["interaction"]["mode"] = "controller"
        self.client.state["handInput"]["active"] = True
        result = self.replay.run(False)
        self.assertTrue(result["ok"])
        self.assertEqual(self.client.commits(), [])
        self.assertEqual(self.client.waits, [])
        deleted = [r["poseId"] for r in self.client.requests if r["op"] == "hand_pose/delete"]
        self.assertEqual(deleted, list(self.plan["poses"]))

    def test_success_checks_both_commits_and_confirms_release(self):
        self.plan["playbackRate"] = 0.1
        self.client.state["capabilities"]["hand_playback_rate_v1"] = {"supported": True, "version": 1}
        result = self.replay.run(True)
        self.assertTrue(result["releaseConfirmed"])
        self.assertFalse(result["guestResultAvailable"])
        self.assertEqual(len(self.client.commits()), 1)
        self.assertEqual(self.client.waits, [(17, 10.8)])
        commits = [r for r in self.client.requests if r["op"] == "hand_timeline/commit"]
        self.assertEqual(commits[0]["checks"], commits[1]["checks"])
        events = [e for e in self.journal.events if e["event"] == "request"
                  and e["request"]["op"] == "hand_timeline/commit" and not e["request"]["dryRun"]]
        self.assertEqual(len(events), 1)
        self.assertEqual(events[0]["request"]["requestId"], self.client.commits()[0]["requestId"])

    def test_dry_run_rejection_and_warning_do_not_commit(self):
        for preview in (
                dict(self.client.preview, valid=False),
                dict(self.client.preview, checks={"issueCount": 2}),
                dict(self.client.preview, accepted=True),
                dict(self.client.preview, checks={}),
        ):
            client = FakeClient(self.plan)
            client.preview = preview
            with self.assertRaises(ClientError):
                Replay(client, self.journal, self.plan).run(True)
            self.assertEqual(client.commits(), [])

    def test_allow_warnings_does_not_bypass_reject(self):
        self.client.preview["checks"]["issueCount"] = 1
        self.replay.allow_warnings = True
        self.assertTrue(self.replay.run(True)["ok"])
        self.client.preview["valid"] = False
        count = len(self.client.commits())
        with self.assertRaises(ClientError):
            self.replay.run(True)
        self.assertEqual(len(self.client.commits()), count)

    def test_unknown_commit_is_never_retried_or_stopped(self):
        self.client.failure = ClientError("transport", "Lost commit response", outcomeUnknown=True)
        with self.assertRaises(ClientError) as caught:
            self.replay.run(True)
        self.assertTrue(caught.exception.details["outcomeUnknown"])
        self.assertEqual(len(self.client.commits()), 1)
        self.assertFalse(any(r["op"] in ("stop_hand_action", "hand_timeline/discard",
                                         "hand_pose/delete") for r in self.client.requests))

    def test_missing_action_id_is_unknown_and_not_retried(self):
        self.client.missing_action_id = True
        with self.assertRaises(ClientError) as caught:
            self.replay.run(True)
        self.assertTrue(caught.exception.details["outcomeUnknown"])
        self.assertEqual(len(self.client.commits()), 1)
        self.assertEqual(self.client.waits, [])

    def test_wait_timeout_keeps_action_id_and_does_not_stop(self):
        self.client.wait_failure = ClientError("wait_timeout", "Still running", outcomeUnknown=True)
        with self.assertRaises(ClientError):
            self.replay.run(True)
        self.assertEqual(self.replay.action_id, 17)
        self.assertEqual(len(self.client.commits()), 1)
        self.assertFalse(any(r["op"] == "stop_hand_action" for r in self.client.requests))

    def test_cleanup_errors_cannot_report_release_success(self):
        self.client.cleanup_errors = ["no-hand submission failed"]
        with self.assertRaises(ClientError) as caught:
            self.replay.run(True)
        self.assertEqual(caught.exception.kind, "action_failed")

    def test_failed_action_observes_release_without_retry(self):
        self.client.wait_failure = ClientError("action_failed", "Stopped")
        with self.assertRaises(ClientError) as caught:
            self.replay.run(True)
        self.assertTrue(caught.exception.details["releaseObserved"])
        self.assertEqual(len(self.client.commits()), 1)

    def test_busy_state_after_completion_is_not_release_success(self):
        original = self.client.wait_hand_action

        def finish_with_gaze_active(action_id, timeout):
            result = original(action_id, timeout)
            self.client.state["gazeInput"]["active"] = True
            return result

        self.client.wait_hand_action = finish_with_gaze_active
        with self.assertRaises(ClientError):
            self.replay.run(True)

    def test_response_log_failure_preserves_action_id(self):
        original = self.journal.write

        def fail_after_commit(event, **fields):
            if event == "response" and fields.get("response", {}).get("data", {}).get("actionId") == 17:
                raise OSError("Disk full after receiving actionId")
            original(event, **fields)

        self.journal.write = fail_after_commit
        with self.assertRaises(OSError):
            self.replay.run(True)
        self.assertEqual(self.replay.action_id, 17)
        self.assertEqual(len(self.client.commits()), 1)
        self.assertEqual(self.replay.pending_request["op"], "hand_timeline/commit")

    def test_journal_failure_before_commit_prevents_submission(self):
        original = self.journal.write

        def fail_before_commit(event, **fields):
            request = fields.get("request", {})
            if (event == "request" and request.get("op") == "hand_timeline/commit"
                    and not request.get("dryRun")):
                raise OSError("Disk full")
            original(event, **fields)

        self.journal.write = fail_before_commit
        with self.assertRaises(OSError):
            self.replay.run(True)
        self.assertEqual(self.client.commits(), [])


class WireHandler(socketserver.StreamRequestHandler):
    def handle(self):
        header = self.rfile.read(8)
        if len(header) != 8:
            return
        command, length = struct.unpack(">II", header)
        if command != 2:
            return
        request = json.loads(self.rfile.read(length))
        try:
            response = self.server.fake.request(request)
        except ClientError:
            # Model a lost response after the server receives the write.
            return
        payload = encode(response)
        self.wfile.write(struct.pack(">I", len(payload)) + payload)


class CliTests(unittest.TestCase):
    def run_online(self, mode, directory, drop_commit=False):
        plan = custom_plan()
        path = Path(directory) / "plan.json"
        path.write_text(json.dumps(plan), encoding="utf-8")
        fake = FakeClient(plan)
        if drop_commit:
            fake.failure = ClientError("transport", "Lost commit")
        with socketserver.TCPServer(("127.0.0.1", 0), WireHandler) as server:
            server.fake = fake
            thread = threading.Thread(target=server.serve_forever, kwargs={"poll_interval": 0.01})
            thread.start()
            try:
                result = subprocess.run(
                    [sys.executable, str(ROOT / "scripts/replay_hand_plan.py"), mode, str(path),
                     "--port", str(server.server_address[1]), "--journal", str(Path(directory) / "run.jsonl")],
                    cwd=directory, env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"),
                    capture_output=True, text=True, timeout=20,
                )
            finally:
                server.shutdown()
                thread.join(timeout=5)
        return result, fake

    def test_cli_validate_never_connects_and_runs_outside_package(self):
        with tempfile.TemporaryDirectory() as directory:
            result = subprocess.run(
                [sys.executable, str(ROOT / "scripts/replay_hand_plan.py"), "validate",
                 str(ROOT / "references/hand-template.plan.json"), "--port", "1"],
                cwd=directory, env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"),
                capture_output=True, text=True, timeout=20,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(json.loads(result.stdout)["mode"], "validate")

    def test_cli_dry_run_over_real_tcp(self):
        with tempfile.TemporaryDirectory() as directory:
            result, fake = self.run_online("dry-run", directory)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(json.loads(result.stdout)["preview"]["dispatchScope"], "none")
            self.assertEqual(fake.commits(), [])

    def test_cli_play_and_journal_over_real_tcp(self):
        with tempfile.TemporaryDirectory() as directory:
            result, fake = self.run_online("play", directory)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(json.loads(result.stdout)["releaseConfirmed"])
            self.assertEqual(len(fake.commits()), 1)
            journal = [json.loads(line) for line in (Path(directory) / "run.jsonl").read_text().splitlines()]
            self.assertEqual(journal[0]["event"], "start")
            self.assertEqual(journal[-1]["event"], "result")
            registered = [r["poseId"] for r in fake.requests if r["op"] == "hand_pose/put"]
            self.assertTrue(all(name.startswith("replay-") for name in registered))

    def test_cli_lost_commit_is_unknown_and_not_retried(self):
        with tempfile.TemporaryDirectory() as directory:
            result, fake = self.run_online("play", directory, drop_commit=True)
            self.assertEqual(result.returncode, 3, result.stderr)
            self.assertTrue(json.loads(result.stderr)["error"]["outcomeUnknown"])
            self.assertEqual(len(fake.commits()), 1)
            self.assertFalse(any(r["op"] == "stop_hand_action" for r in fake.requests))


if __name__ == "__main__":
    unittest.main(verbosity=2)
