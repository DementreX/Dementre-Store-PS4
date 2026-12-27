#!/usr/bin/env python3
"""Read one device export or emit an explicitly untested build record. Never publishes."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

TESTS = {
    "firmware", "graphics", "pad", "storage", "space", "sqlite", "catalog",
    "search", "parser", "entropy", "network", "dns", "tls_ca", "update_key",
    "github", "torrent", "installer", "installed_apps", "sleep",
}
STATUSES = {"PASS", "FAIL", "BLOCKED", "NOT TESTED", "BUILD ONLY"}
BACKENDS = {"NATIVE", "FALLBACK", "UNAVAILABLE"}
STEPS = {
    "pad_reconnect": {"pad-sleep", "pad-rebind", "pad-buttons"},
    "peer_session": {"session-order", "session-frames", "session-switch"},
    "peer_buffers": {"blocks-window", "blocks-restart"},
    "peer_retry": {"retry-clock", "retry-pause", "retry-permanent"},
    "magnet_metadata": {"magnet-card", "magnet-frame", "magnet-hash"},
    "catalog_vr": {"vr-parser", "vr-sections", "vr-filter"},
    "github": {"http_init", "http_template", "http_connect", "http_send", "http_status", "http_read", "http_close"},
    "ca_bundle": {"ca_read", "ca_digest"},
    "tls_ca": {"ca_read", "ca_digest", "ca_parse", "ca_store", "ca_free"},
    "queue_launch": {"queue-fixture", "queue-launch", "queue-handoff", "queue-reopen", "queue-descriptor", "queue-backup", "queue-recovery", "queue-waiting", "queue-packages", "queue-cleanup"},
    "p2p_sockets": {"p2p-mode", "p2p-tcp", "p2p-udp", "p2p-bind", "p2p-empty", "p2p-loop"},
    "catalog": {"catalog-open", "catalog-check", "catalog-links", "catalog-count"},
    "entropy": {"rng-device", "rng-module", "rng-call"},
    "idle_policy": {"idle-clock", "idle-api", "idle-schedule", "idle-recover"},
    "preview_policy": {"preview-fixture", "preview-integrity", "preview-boundary", "preview-controls"},
    "index_sync": {"sync-fixture", "sync-import", "sync-hit", "sync-probe", "sync-rollback", "sync-changed"},
    "space": {"space-packages", "space-db", "space-root", "space-user-path", "space-list",
              "space-service", "space-module", "space-call"},
}


STEPS["github"].update({"http_headers", "http_default"})
STEPS["https"] = STEPS["github"]
STEPS["torrent"] = STEPS["https"] | {"torrent-read", "http_redirect", "http_manual", "http_redirect_denied",
                                    "http_timeout_denied", "torrent-redirect", "curl-request", "torrent-parse"}
STEPS["preview_policy"].update(("preview-headers", "preview-schedule"))
STEPS["release_https"] = STEPS["https"] | {"http_redirect", "http_manual", "http_redirect_denied",
                                         "http_timeout_denied", "curl-request", "probe-sums", "probe-compare"}


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def unique_pairs(items):
    result = {}
    for key, value in items:
        require(key not in result, "duplicate JSON key")
        result[key] = value
    return result


def read_report(path):
    with path.open("rb") as stream:
        raw = stream.read(524289)
    require(0 < len(raw) <= 524288, "invalid report length")
    return json.loads(raw.decode("utf-8"), object_pairs_hook=unique_pairs)


def assess(commit, version, digest, report=None, model=None):
    require(re.fullmatch(r"[a-f0-9]{40}", commit), "expected full Git commit")
    require(re.fullmatch(r"[a-f0-9]{64}", digest), "expected SHA-256 of tested package")
    require(re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:-(?:alpha|beta)\.[0-9]+)?", version),
            "invalid application version")
    result = {
        "commit": commit, "version": version, "package_sha256": digest,
        "stable_release": "BLOCKED", "hardware": "NOT TESTED",
        "matrix": {f"{m}/{fw}": "NOT TESTED" for m in ("Fat", "Slim", "Pro")
                   for fw in ("12.00", "12.02")},
        "manual_checks_required": [
            "physical_provenance", "installation", "repeat_launch", "crash_free",
            "download_resume", "installed_version", "signed_update", "usb_export",
            "long_run", "ram_cpu", "display_modes", "controller_reconnect",
        ],
    }
    # Preserve the meaning of older reports. The SHA-256 probe and the
    # historical OpenSSL parser are independent tests.
    expected = TESTS.copy()
    if not re.fullmatch(r"0\.7\.0-alpha\.[1-4]", version):
        expected.remove("tls_ca")
        expected.update(("ca_bundle", "https", "permissions"))
    alpha = re.fullmatch(r"0\.7\.0-alpha\.(\d+)", version)
    if not alpha or int(alpha[1]) >= 22:
        expected.add("queue_launch")
    if not alpha or int(alpha[1]) >= 23:
        expected.add("p2p_sockets")
    if not alpha or int(alpha[1]) >= 24:
        expected.add("catalog_sizes")
    if not alpha or int(alpha[1]) >= 25:
        expected.add("index_sync")
    if not alpha or int(alpha[1]) >= 26:
        expected.add("preview_policy")
    if not alpha or int(alpha[1]) >= 27:
        expected.add("idle_policy")
    if not alpha or int(alpha[1]) >= 28:
        expected.add("release_https")
    if not alpha or int(alpha[1]) >= 29:
        expected.add("catalog_vr")
    if not alpha or int(alpha[1]) >= 30:
        expected.update(("peer_retry", "magnet_metadata"))
    if not alpha or int(alpha[1]) >= 31:
        expected.add("peer_buffers")
    if not alpha or int(alpha[1]) >= 32:
        expected.add("peer_session")
    if not alpha or int(alpha[1]) >= 36:
        expected.add("pad_reconnect")
    if report is None:
        return result
    require(model in {"Fat", "Slim", "Pro"}, "device model is required")
    require(type(report) is dict and report.get("target") == "orbis", "expected an Orbis report")
    require(report.get("commit") == commit and report.get("version") == version, "different build")
    firmware = report.get("firmware")
    require(firmware in {"12.00", "12.02"}, "firmware outside target matrix")
    # Published Alpha 2 predates checkpoints. Its reports contain only finished tests.
    phase = report.get("phase", "complete")
    require(type(phase) is str and phase in {"running", "complete"}, "invalid report phase")
    if "phase" in report:
        require(type(report.get("started_at")) is int and report["started_at"] > 0,
                "missing start time")
    if phase == "running":
        require(type(report.get("active_test")) is str and report["active_test"] in expected,
                "invalid test checkpoint")
    else:
        require("active_test" not in report and "active_step" not in report, "finished report with active test")
    tests = report.get("tests")
    require(type(tests) is list and len(tests) <= 128 and (tests or phase == "running"), "invalid test list")
    observed = {}
    for entry in tests:
        require(type(entry) is dict, "invalid test")
        name, status = entry.get("id"), entry.get("status")
        require(type(name) is str and name in expected and name not in observed, "unknown or repeated test")
        require(type(status) is str and status in STATUSES, "unknown status")
        require(type(entry.get("backend")) is str and entry["backend"] in BACKENDS, "unknown backend")
        require(all(entry.get(key) == report[key] for key in ("firmware", "version", "commit")),
                "inconsistent run identity")
        require(type(entry.get("code")) is int and type(entry.get("duration_ms")) is int
                and entry["duration_ms"] >= 0 and type(entry.get("unix_time")) is int
                and entry["unix_time"] > 0, "missing or invalid timing or code")
        if status == "PASS":
            require(entry["backend"] != "UNAVAILABLE", "unavailable component marked PASS")
        observed[name] = {"status": status, "code": entry["code"], "duration_ms": entry["duration_ms"]}
    result["phase"] = phase
    if phase == "running":
        active = report["active_test"]
        require(active not in observed, "active test already recorded")
        result["last_checkpoint"] = active
        if "active_step" in report:
            step = report["active_step"]
            require(type(step) is str and step in STEPS.get(active, ()), "invalid test substep")
            result["last_step"] = step
    result["observed"] = observed
    result["missing"] = sorted(expected - observed.keys())
    result["hardware"] = "REVIEW REQUIRED"
    result["matrix"][f"{model}/{firmware}"] = "REVIEW REQUIRED"
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--pkg", type=Path, required=True)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--model", choices=["Fat", "Slim", "Pro"])
    args = parser.parse_args()
    require(bool(args.model) == bool(args.report), "provide model and report together")
    with args.pkg.open("rb") as stream:
        require(stream.read(4) == b"\x7fCNT", "not a package")
        stream.seek(0)
        digest = hashlib.sha256()
        for data in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(data)
    result = assess(args.commit, args.version, digest.hexdigest(),
                    read_report(args.report) if args.report else None, args.model)
    print(json.dumps(result, indent=2, sort_keys=True))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, RecursionError, OSError) as exc:
        print("Rejected:", exc, file=sys.stderr)
        sys.exit(1)
