"""
EMLab Experiment Job Broker v2.0 (Debian VM / Central Server)
=============================================================
FastAPI-based lightweight job broker & measurement data pipeline for Math 350.

Supports:
- Multi-agent job routing via target_agent_id (e.g. 'winxp-lab' for target-pc
  subject and 'win10-sdr' for the Windows 10 RTL-SDR V3 acquisition station).
- Persistent SQLite job queue, execution state, and RF telemetry.
- Binary artifact upload/download (/api/artifacts/upload, /api/artifacts/{name})
  for raw IQ/PSD .npz archives and acquisition metadata JSON files.
- High-precision UTC clock endpoint (/api/time) for RTT-bounded clock sync.
"""

from __future__ import annotations

import json
import os
import re
import sqlite3
import time
import uuid
from datetime import datetime, timezone
from enum import Enum
from pathlib import Path
from typing import Any, Dict, List, Optional

from fastapi import FastAPI, File, HTTPException, Request, UploadFile, status
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse
from pydantic import BaseModel, Field

BASE_DIR = Path(__file__).resolve().parent
DATA_DIR = BASE_DIR / "data"
ARTIFACTS_DIR = DATA_DIR / "artifacts"
DATA_DIR.mkdir(parents=True, exist_ok=True)
ARTIFACTS_DIR.mkdir(parents=True, exist_ok=True)
DB_PATH = DATA_DIR / "broker_jobs.db"


class JobStatus(str, Enum):
    PENDING = "pending"
    ASSIGNED = "assigned"
    RUNNING = "running"
    COMPLETED = "completed"
    FAILED = "failed"
    CANCELLED = "cancelled"
    TIMEOUT = "timeout"


def get_db():
    conn = sqlite3.connect(str(DB_PATH), check_same_thread=False)
    conn.row_factory = sqlite3.Row
    return conn


def init_db():
    with get_db() as conn:
        conn.execute("""
            CREATE TABLE IF NOT EXISTS jobs (
                job_id TEXT PRIMARY KEY,
                operation TEXT NOT NULL,
                params_json TEXT NOT NULL,
                status TEXT NOT NULL,
                created_at TEXT NOT NULL,
                assigned_at TEXT,
                completed_at TEXT,
                agent_id TEXT,
                target_agent_id TEXT DEFAULT 'winxp-lab',
                result_json TEXT,
                error_msg TEXT
            )
        """)
        # Safe schema migration for existing DBs
        cols = [r["name"] for r in conn.execute("PRAGMA table_info(jobs)").fetchall()]
        if "target_agent_id" not in cols:
            conn.execute("ALTER TABLE jobs ADD COLUMN target_agent_id TEXT DEFAULT 'winxp-lab'")
        conn.execute("""
            CREATE TABLE IF NOT EXISTS agents (
                agent_id TEXT PRIMARY KEY,
                hostname TEXT,
                ip TEXT,
                version TEXT,
                os_desc TEXT,
                last_heartbeat TEXT NOT NULL,
                status TEXT NOT NULL,
                active_job_id TEXT,
                metadata_json TEXT
            )
        """)
        conn.execute("""
            CREATE TABLE IF NOT EXISTS rf_samples (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                timestamp TEXT NOT NULL,
                job_id TEXT,
                center_freq_hz REAL,
                sample_rate_hz REAL,
                power_db REAL,
                metadata_json TEXT
            )
        """)
        conn.commit()


init_db()

app = FastAPI(
    title="EMLab Experiment Job Broker",
    version="2.0.0",
    description="Centralized experiment job broker & RF measurement pipeline for Math 350",
)

app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],
    allow_credentials=True,
    allow_methods=["*"],
    allow_headers=["*"],
)


class SubmitJobRequest(BaseModel):
    job_id: Optional[str] = Field(default=None)
    operation: str = Field(...)
    params: Dict[str, Any] = Field(default_factory=dict)
    timeout_sec: float = Field(default=60.0)
    target_agent_id: str = Field(default="winxp-lab")


class JobResultSubmission(BaseModel):
    agent_id: str
    job_id: str
    status: str
    stdout: Optional[str] = ""
    stderr: Optional[str] = ""
    exit_code: Optional[int] = 0
    start_timestamp: Optional[str] = None
    completion_timestamp: Optional[str] = None
    duration_ms: Optional[float] = 0.0
    data: Optional[Dict[str, Any]] = None
    raw: Optional[Dict[str, Any]] = None


class AgentHeartbeat(BaseModel):
    agent_id: str = "winxp-lab"
    hostname: Optional[str] = "UNKNOWN"
    ip: Optional[str] = None
    version: Optional[str] = "2.0.0"
    os_desc: Optional[str] = ""
    active_job_id: Optional[str] = None
    metadata: Optional[Dict[str, Any]] = None


@app.get("/")
def get_root():
    return {
        "service": "EMLab Experiment Job Broker",
        "version": "2.0.0",
        "status": "ready",
        "utc_time": datetime.now(timezone.utc).isoformat(),
        "utc_ns": time.time_ns(),
    }


@app.get("/health")
def health_check():
    return {"status": "ok", "timestamp": datetime.now(timezone.utc).isoformat(), "utc_ns": time.time_ns()}


@app.get("/api/time")
def get_server_time():
    return {"utc_iso": datetime.now(timezone.utc).isoformat(), "utc_ns": time.time_ns()}


@app.post("/api/jobs")
def submit_job(req: SubmitJobRequest):
    job_id = req.job_id or f"job-{uuid.uuid4().hex[:12]}"
    now_utc = datetime.now(timezone.utc).isoformat()
    target = req.target_agent_id or "winxp-lab"

    with get_db() as conn:
        row = conn.execute("SELECT job_id, status FROM jobs WHERE job_id = ?", (job_id,)).fetchone()
        if row:
            raise HTTPException(
                status_code=status.HTTP_409_CONFLICT,
                detail=f"Job ID '{job_id}' already exists with status '{row['status']}'"
            )

        conn.execute(
            """
            INSERT INTO jobs (job_id, operation, params_json, status, created_at, target_agent_id)
            VALUES (?, ?, ?, ?, ?, ?)
            """,
            (job_id, req.operation, json.dumps(req.params), JobStatus.PENDING.value, now_utc, target)
        )
        conn.commit()

    return {
        "job_id": job_id,
        "operation": req.operation,
        "target_agent_id": target,
        "status": JobStatus.PENDING.value,
        "created_at": now_utc
    }


@app.get("/api/jobs/{job_id}")
def get_job_status(job_id: str):
    with get_db() as conn:
        row = conn.execute("SELECT * FROM jobs WHERE job_id = ?", (job_id,)).fetchone()
        if not row:
            raise HTTPException(status_code=status.HTTP_404_NOT_FOUND, detail=f"Job '{job_id}' not found")

        res_obj = None
        if row["result_json"]:
            try:
                res_obj = json.loads(row["result_json"])
            except Exception:
                res_obj = {"raw_text": row["result_json"]}

        return {
            "job_id": row["job_id"],
            "operation": row["operation"],
            "target_agent_id": row["target_agent_id"],
            "status": row["status"],
            "created_at": row["created_at"],
            "assigned_at": row["assigned_at"],
            "completed_at": row["completed_at"],
            "agent_id": row["agent_id"],
            "result": res_obj,
            "error_msg": row["error_msg"]
        }


@app.post("/api/jobs/{job_id}/cancel")
def cancel_job(job_id: str):
    now_utc = datetime.now(timezone.utc).isoformat()
    with get_db() as conn:
        row = conn.execute("SELECT status FROM jobs WHERE job_id = ?", (job_id,)).fetchone()
        if not row:
            raise HTTPException(status_code=status.HTTP_404_NOT_FOUND, detail=f"Job '{job_id}' not found")
        if row["status"] in [JobStatus.COMPLETED.value, JobStatus.FAILED.value, JobStatus.CANCELLED.value]:
            return {"job_id": job_id, "status": row["status"], "detail": "Job already concluded"}

        conn.execute(
            "UPDATE jobs SET status = ?, completed_at = ?, error_msg = ? WHERE job_id = ?",
            (JobStatus.CANCELLED.value, now_utc, "Cancelled by controller request", job_id)
        )
        conn.commit()

    return {"job_id": job_id, "status": JobStatus.CANCELLED.value, "cancelled_at": now_utc}


@app.get("/api/jobs")
def list_jobs(limit: int = 50, status_filter: Optional[str] = None, target_agent_id: Optional[str] = None):
    with get_db() as conn:
        q = "SELECT * FROM jobs WHERE 1=1"
        args: List[Any] = []
        if status_filter:
            q += " AND status = ?"
            args.append(status_filter)
        if target_agent_id:
            q += " AND COALESCE(target_agent_id, 'winxp-lab') = ?"
            args.append(target_agent_id)
        q += " ORDER BY created_at DESC LIMIT ?"
        args.append(limit)
        rows = conn.execute(q, tuple(args)).fetchall()

        out = []
        for r in rows:
            res_obj = None
            if r["result_json"]:
                try:
                    res_obj = json.loads(r["result_json"])
                except Exception:
                    res_obj = None
            out.append({
                "job_id": r["job_id"],
                "operation": r["operation"],
                "target_agent_id": r["target_agent_id"],
                "status": r["status"],
                "created_at": r["created_at"],
                "completed_at": r["completed_at"],
                "agent_id": r["agent_id"],
                "result": res_obj
            })
        return {"total": len(out), "jobs": out}


@app.get("/api/agent/poll")
def agent_poll(agent_id: str = "winxp-lab", request: Request = None):
    now_utc = datetime.now(timezone.utc).isoformat()
    client_ip = request.client.host if request and request.client else "unknown"

    with get_db() as conn:
        row = conn.execute(
            """
            SELECT * FROM jobs
            WHERE status = ? AND COALESCE(target_agent_id, 'winxp-lab') = ?
            ORDER BY created_at ASC LIMIT 1
            """,
            (JobStatus.PENDING.value, agent_id)
        ).fetchone()

        if not row:
            conn.execute(
                """
                INSERT INTO agents (agent_id, ip, last_heartbeat, status)
                VALUES (?, ?, ?, 'online')
                ON CONFLICT(agent_id) DO UPDATE SET
                    ip = excluded.ip,
                    last_heartbeat = excluded.last_heartbeat,
                    status = 'online'
                """,
                (agent_id, client_ip, now_utc)
            )
            conn.commit()
            return {"job_available": False}

        job_id = row["job_id"]
        conn.execute(
            """
            UPDATE jobs
            SET status = ?, assigned_at = ?, agent_id = ?
            WHERE job_id = ?
            """,
            (JobStatus.ASSIGNED.value, now_utc, agent_id, job_id)
        )
        conn.commit()

        params = {}
        if row["params_json"]:
            try:
                params = json.loads(row["params_json"])
            except Exception:
                params = {}

        return {
            "job_available": True,
            "job_id": job_id,
            "operation": row["operation"],
            "params": params,
            "assigned_at": now_utc
        }


@app.post("/api/agent/result")
def agent_submit_result(res: JobResultSubmission):
    now_utc = datetime.now(timezone.utc).isoformat()
    final_status = JobStatus.COMPLETED.value if res.status in ["ok", "completed"] else JobStatus.FAILED.value
    if res.status == "timeout":
        final_status = JobStatus.TIMEOUT.value
    elif res.status == "cancelled":
        final_status = JobStatus.CANCELLED.value

    envelope = {
        "request_id": res.job_id,
        "operation": "",
        "status": res.status,
        "stdout": res.stdout or "",
        "stderr": res.stderr or "",
        "exit_code": res.exit_code,
        "start_timestamp": res.start_timestamp or now_utc,
        "completion_timestamp": res.completion_timestamp or now_utc,
        "duration_ms": res.duration_ms or 0.0,
        "data": res.data or {},
        "raw": res.raw or {}
    }

    with get_db() as conn:
        row = conn.execute("SELECT operation FROM jobs WHERE job_id = ?", (res.job_id,)).fetchone()
        if row:
            envelope["operation"] = row["operation"]

        conn.execute(
            """
            UPDATE jobs
            SET status = ?, completed_at = ?, agent_id = ?, result_json = ?, error_msg = ?
            WHERE job_id = ?
            """,
            (final_status, now_utc, res.agent_id, json.dumps(envelope), res.stderr, res.job_id)
        )
        conn.commit()

    return {"status": "ok", "job_id": res.job_id, "saved": True}


@app.post("/api/agent/heartbeat")
def agent_heartbeat(hb: AgentHeartbeat, request: Request = None):
    now_utc = datetime.now(timezone.utc).isoformat()
    client_ip = hb.ip or (request.client.host if request and request.client else "unknown")
    meta_str = json.dumps(hb.metadata) if hb.metadata else None

    with get_db() as conn:
        conn.execute(
            """
            INSERT INTO agents (agent_id, hostname, ip, version, os_desc, last_heartbeat, status, active_job_id, metadata_json)
            VALUES (?, ?, ?, ?, ?, ?, 'online', ?, ?)
            ON CONFLICT(agent_id) DO UPDATE SET
                hostname = COALESCE(excluded.hostname, agents.hostname),
                ip = excluded.ip,
                version = COALESCE(excluded.version, agents.version),
                os_desc = COALESCE(excluded.os_desc, agents.os_desc),
                last_heartbeat = excluded.last_heartbeat,
                status = 'online',
                active_job_id = excluded.active_job_id,
                metadata_json = COALESCE(excluded.metadata_json, agents.metadata_json)
            """,
            (hb.agent_id, hb.hostname, client_ip, hb.version, hb.os_desc, now_utc, hb.active_job_id, meta_str)
        )
        conn.commit()

    return {"status": "ok", "utc_time": now_utc, "utc_ns": time.time_ns()}


@app.get("/api/agents")
def list_agents():
    with get_db() as conn:
        rows = conn.execute("SELECT * FROM agents").fetchall()
        out = []
        for r in rows:
            meta = None
            if r["metadata_json"]:
                try:
                    meta = json.loads(r["metadata_json"])
                except Exception:
                    pass
            out.append({
                "agent_id": r["agent_id"],
                "hostname": r["hostname"],
                "ip": r["ip"],
                "version": r["version"],
                "os_desc": r["os_desc"],
                "last_heartbeat": r["last_heartbeat"],
                "status": r["status"],
                "active_job_id": r["active_job_id"],
                "metadata": meta
            })
        return {"agents": out}


# --- Binary / Measurement Artifact Transfer Endpoints ---

_SAFE_NAME_RE = re.compile(r"^[A-Za-z0-9._-]{1,180}$")


def _safe_artifact_path(filename: str) -> Path:
    if not _SAFE_NAME_RE.match(filename) or ".." in filename:
        raise HTTPException(status_code=400, detail="Invalid artifact filename")
    return ARTIFACTS_DIR / filename


@app.post("/api/artifacts/raw/{filename}")
async def upload_artifact_raw(filename: str, request: Request):
    """Upload raw binary bytes (e.g. .npz or .json) without requiring python-multipart."""
    dest = _safe_artifact_path(filename)
    body = await request.body()
    if len(body) > 250 * 1024 * 1024:
        raise HTTPException(status_code=413, detail="Artifact exceeds 250 MB limit")
    dest.write_bytes(body)
    return {
        "status": "ok",
        "filename": filename,
        "size_bytes": len(body),
        "saved_utc": datetime.now(timezone.utc).isoformat()
    }


@app.get("/api/artifacts")
def list_artifacts():
    files = []
    for p in sorted(ARTIFACTS_DIR.iterdir(), key=lambda x: x.stat().st_mtime, reverse=True):
        if p.is_file():
            st = p.stat()
            files.append({
                "filename": p.name,
                "size_bytes": st.st_size,
                "modified_utc": datetime.fromtimestamp(st.st_mtime, tz=timezone.utc).isoformat()
            })
    return {"total": len(files), "artifacts": files}


@app.get("/api/artifacts/{filename}")
def download_artifact(filename: str):
    dest = _safe_artifact_path(filename)
    if not dest.exists():
        raise HTTPException(status_code=404, detail="Artifact not found")
    return FileResponse(path=str(dest), filename=filename)


# --- Legacy & Live RF Stream Endpoints ---

class RFSamplePayload(BaseModel):
    center_freq_hz: float
    sample_rate_hz: float
    power_db: float
    job_id: Optional[str] = None
    metadata: Optional[Dict[str, Any]] = None


@app.post("/api/rf/samples")
def ingest_rf_sample(payload: RFSamplePayload):
    now_utc = datetime.now(timezone.utc).isoformat()
    meta_str = json.dumps(payload.metadata) if payload.metadata else None

    with get_db() as conn:
        conn.execute(
            """
            INSERT INTO rf_samples (timestamp, job_id, center_freq_hz, sample_rate_hz, power_db, metadata_json)
            VALUES (?, ?, ?, ?, ?, ?)
            """,
            (now_utc, payload.job_id, payload.center_freq_hz, payload.sample_rate_hz, payload.power_db, meta_str)
        )
        conn.commit()

    return {"status": "ok", "saved_at": now_utc}


@app.get("/api/rf/samples")
def get_rf_samples(job_id: Optional[str] = None, limit: int = 100):
    with get_db() as conn:
        if job_id:
            rows = conn.execute(
                "SELECT * FROM rf_samples WHERE job_id = ? ORDER BY id DESC LIMIT ?",
                (job_id, limit)
            ).fetchall()
        else:
            rows = conn.execute(
                "SELECT * FROM rf_samples ORDER BY id DESC LIMIT ?",
                (limit,)
            ).fetchall()

        out = []
        for r in rows:
            meta = None
            if r["metadata_json"]:
                try:
                    meta = json.loads(r["metadata_json"])
                except Exception:
                    pass
            out.append({
                "id": r["id"],
                "timestamp": r["timestamp"],
                "job_id": r["job_id"],
                "center_freq_hz": r["center_freq_hz"],
                "sample_rate_hz": r["sample_rate_hz"],
                "power_db": r["power_db"],
                "metadata": meta
            })
        return {"total": len(out), "samples": out}


if __name__ == "__main__":
    import uvicorn
    uvicorn.run("emlab_broker:app", host="0.0.0.0", port=8000, reload=False)
