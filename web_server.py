import base64
import csv
import io
import json
import os
import shutil
import sqlite3
import subprocess
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, unquote, urlsplit


PROJECT_ROOT = os.path.dirname(os.path.abspath(__file__))
WEB_ROOT = os.path.join(PROJECT_ROOT, "web")
VERCEL_DEPLOYMENT = bool(os.environ.get("VERCEL"))
USE_TEMP_RUNTIME = VERCEL_DEPLOYMENT or not os.access(PROJECT_ROOT, os.W_OK)
TEMP_RUNTIME_ROOT = "/tmp/damcrackshm"
RUNTIME_ROOT = TEMP_RUNTIME_ROOT if USE_TEMP_RUNTIME else PROJECT_ROOT
if USE_TEMP_RUNTIME and VERCEL_DEPLOYMENT:
    DATA_ROOT = os.path.join(PROJECT_ROOT, "data")
else:
    DATA_ROOT = RUNTIME_ROOT if USE_TEMP_RUNTIME else os.path.join(PROJECT_ROOT, "data")
UPLOADS_ROOT = os.path.join(RUNTIME_ROOT, "uploads")
LATEST_INPUT_PATH = os.path.join(
    RUNTIME_ROOT if USE_TEMP_RUNTIME else WEB_ROOT, "latest_input.jpg"
)
LATEST_OUTPUT_PATH = os.path.join(
    RUNTIME_ROOT if USE_TEMP_RUNTIME else WEB_ROOT, "latest_output.jpg"
)
EXECUTABLE_CANDIDATES = (
    os.path.join(PROJECT_ROOT, "build", "Release", "DamCrackSHM.exe"),
    os.path.join(PROJECT_ROOT, "build", "DamCrackSHM"),
)
ANALYSIS_LOCK_PATH = os.path.join(RUNTIME_ROOT, ".web_analysis.lock")
MAX_REQUEST_BYTES = 24 * 1024 * 1024
ALLOWED_IMAGE_EXTENSIONS = {".jpg", ".jpeg", ".png", ".bmp"}
INSPECTION_COLUMNS = (
    "id",
    "timestamp_unix",
    "timestamp_iso",
    "zone_id",
    "source_name",
    "is_crack",
    "confidence",
    "max_width_mm",
    "avg_width_mm",
    "length_mm",
    "density_percent",
    "shi_score",
    "severity_tier",
    "delta_width_mm",
    "delta_length_mm",
    "delta_shi_score",
    "growth_rate_mm_per_day",
    "propagation_alert",
)
CONTENT_TYPES = {
    ".css": "text/css; charset=utf-8",
    ".html": "text/html; charset=utf-8",
    ".ico": "image/x-icon",
    ".jpg": "image/jpeg",
    ".jpeg": "image/jpeg",
    ".js": "text/javascript; charset=utf-8",
    ".json": "application/json; charset=utf-8",
    ".png": "image/png",
    ".svg": "image/svg+xml",
    ".webp": "image/webp",
}


def detect_executable():
    for candidate in EXECUTABLE_CANDIDATES:
        if os.path.isfile(candidate):
            return candidate
    return None


EXECUTABLE = detect_executable()


def get_database_path():
    preferred_path = os.path.join(DATA_ROOT, "dam_inspections.db")
    if VERCEL_DEPLOYMENT:
        return preferred_path
    if USE_TEMP_RUNTIME:
        return preferred_path
    if os.path.isfile(preferred_path):
        return preferred_path
    return os.path.join(PROJECT_ROOT, "dam_inspections.db")


def empty_history():
    return {"zones": [], "records": []}


def table_exists(connection):
    return connection.execute(
        "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'inspections'"
    ).fetchone() is not None


def latest_record_for_zone(database_path, zone_id):
    if not os.path.isfile(database_path):
        return None
    with sqlite3.connect(database_path, timeout=15.0) as connection:
        connection.row_factory = sqlite3.Row
        if not table_exists(connection):
            return None
        row = connection.execute(
            "SELECT * FROM inspections WHERE zone_id = ? ORDER BY id DESC LIMIT 1",
            (zone_id,),
        ).fetchone()
        return dict(row) if row is not None else None


def sanitize_upload_name(filename):
    basename = os.path.basename(filename.replace("\\", "/"))
    cleaned = "".join(
        character if character.isalnum() or character in "._-" else "_"
        for character in basename
    ).strip("._")
    if not cleaned:
        raise ValueError("filename does not contain a usable name")
    extension = os.path.splitext(cleaned)[1].lower()
    if extension not in ALLOWED_IMAGE_EXTENSIONS:
        raise ValueError("Only JPG, JPEG, PNG, and BMP uploads are supported")
    stem = os.path.splitext(cleaned)[0].strip("._") or "inspection"
    return stem, extension


def write_upload(stem, extension, image_bytes):
    os.makedirs(UPLOADS_ROOT, exist_ok=True)
    while True:
        filename = "{}_{}{}".format(stem, time.time_ns(), extension)
        path = os.path.join(UPLOADS_ROOT, filename)
        try:
            with open(path, "xb") as uploaded_file:
                uploaded_file.write(image_bytes)
            return path
        except FileExistsError:
            time.sleep(0.001)


def acquire_analysis_lock():
    deadline = time.time() + 130.0
    token = str(time.time_ns()).encode("ascii")
    while True:
        try:
            descriptor = os.open(
                ANALYSIS_LOCK_PATH, os.O_CREAT | os.O_EXCL | os.O_WRONLY
            )
            os.write(descriptor, token)
            return descriptor, token
        except FileExistsError:
            try:
                if time.time() - os.path.getmtime(ANALYSIS_LOCK_PATH) > 125.0:
                    os.remove(ANALYSIS_LOCK_PATH)
                    continue
            except FileNotFoundError:
                continue
            if time.time() >= deadline:
                raise TimeoutError("Another analysis is still running")
            time.sleep(0.1)


def release_analysis_lock(lock):
    descriptor, token = lock
    os.close(descriptor)
    owns_lock = False
    try:
        with open(ANALYSIS_LOCK_PATH, "rb") as lock_file:
            owns_lock = lock_file.read() == token
    except FileNotFoundError:
        pass
    if owns_lock:
        os.remove(ANALYSIS_LOCK_PATH)


class DashboardHandler(BaseHTTPRequestHandler):
    server_version = "DamCrackSHM/1.0"

    def end_headers(self):
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.send_header("Permissions-Policy", "camera=(self)")
        self.send_header("X-Content-Type-Options", "nosniff")
        super().end_headers()

    def send_json(self, status_code, value):
        body = json.dumps(value, ensure_ascii=False).encode("utf-8")
        self.send_response(status_code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def send_bytes(self, status_code, content_type, body, extra_headers=None):
        self.send_response(status_code)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        if extra_headers:
            for name, value in extra_headers.items():
                self.send_header(name, value)
        self.end_headers()
        self.wfile.write(body)

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_GET(self):
        parsed_url = urlsplit(self.path)
        if parsed_url.path == "/api/history":
            self.handle_history(parse_qs(parsed_url.query))
        elif parsed_url.path == "/api/export-csv":
            self.handle_export_csv()
        elif parsed_url.path == "/latest_input.jpg":
            self.serve_latest_image(LATEST_INPUT_PATH)
        elif parsed_url.path == "/latest_output.jpg":
            self.serve_latest_image(LATEST_OUTPUT_PATH)
        else:
            self.serve_static_file(parsed_url.path)

    def do_POST(self):
        if urlsplit(self.path).path != "/api/analyze":
            self.send_json(404, {"status": "error", "error": "Not found"})
            return

        try:
            content_length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            self.send_json(400, {"status": "error", "error": "Invalid Content-Length"})
            return
        if content_length <= 0:
            self.send_json(400, {"status": "error", "error": "Request body is required"})
            return
        if content_length > MAX_REQUEST_BYTES:
            self.send_json(413, {"status": "error", "error": "Upload is too large"})
            return

        try:
            payload = json.loads(self.rfile.read(content_length).decode("utf-8"))
            if not isinstance(payload, dict):
                raise ValueError("JSON request must be an object")
            self.handle_analyze(payload)
        except (UnicodeDecodeError, ValueError, base64.binascii.Error) as error:
            self.send_json(400, {"status": "error", "error": str(error)})
        except (OSError, sqlite3.Error) as error:
            self.send_json(500, {"status": "error", "error": str(error)})

    def handle_history(self, query):
        zone_values = query.get("zone", [])
        zone_id = zone_values[0] if zone_values else None
        database_path = get_database_path()
        if not os.path.isfile(database_path):
            self.send_json(200, empty_history())
            return

        try:
            with sqlite3.connect(database_path, timeout=15.0) as connection:
                connection.row_factory = sqlite3.Row
                if not table_exists(connection):
                    self.send_json(200, empty_history())
                    return
                zones = [
                    row[0]
                    for row in connection.execute(
                        "SELECT DISTINCT zone_id FROM inspections "
                        "WHERE zone_id IS NOT NULL ORDER BY zone_id ASC"
                    )
                ]
                if zone_id:
                    rows = connection.execute(
                        "SELECT * FROM inspections WHERE zone_id = ? "
                        "ORDER BY timestamp_unix ASC, id ASC",
                        (zone_id,),
                    ).fetchall()
                else:
                    rows = connection.execute(
                        "SELECT * FROM inspections ORDER BY timestamp_unix ASC, id ASC"
                    ).fetchall()
            self.send_json(
                200,
                {"zones": zones, "records": [dict(row) for row in rows]},
            )
        except sqlite3.Error as error:
            self.send_json(500, {"status": "error", "error": str(error)})

    def handle_export_csv(self):
        database_path = get_database_path()
        output = io.StringIO(newline="")
        writer = csv.writer(output, lineterminator="\r\n")
        if not os.path.isfile(database_path):
            writer.writerow(INSPECTION_COLUMNS)
        else:
            try:
                with sqlite3.connect(database_path, timeout=15.0) as connection:
                    if not table_exists(connection):
                        writer.writerow(INSPECTION_COLUMNS)
                    else:
                        cursor = connection.execute(
                            "SELECT * FROM inspections ORDER BY id ASC"
                        )
                        writer.writerow([column[0] for column in cursor.description])
                        writer.writerows(cursor.fetchall())
            except sqlite3.Error as error:
                self.send_json(500, {"status": "error", "error": str(error)})
                return

        body = output.getvalue().encode("utf-8")
        self.send_bytes(
            200,
            "text/csv; charset=utf-8",
            body,
            {
                "Content-Disposition":
                    'attachment; filename="dam_inspections_report.csv"'
            },
        )

    @staticmethod
    def parse_finite_number(value, name, allow_zero):
        if isinstance(value, bool):
            raise ValueError(name + " must be a number")
        try:
            parsed_value = float(value)
        except (TypeError, ValueError) as error:
            raise ValueError(name + " must be a number") from error
        if parsed_value != parsed_value or abs(parsed_value) == float("inf"):
            raise ValueError(name + " must be finite")
        invalid_range = parsed_value < 0.0 if allow_zero else parsed_value <= 0.0
        if invalid_range:
            raise ValueError(name + " is outside the allowed range")
        return parsed_value

    def handle_analyze(self, payload):
        filename = payload.get("filename")
        image_base64 = payload.get("image_base64")
        zone_id = payload.get("zone_id", "DAM_ZONE_01")
        if not isinstance(filename, str) or not filename.strip():
            raise ValueError("filename must be a non-empty string")
        if not isinstance(image_base64, str) or not image_base64:
            raise ValueError("image_base64 must be a non-empty string")
        if not isinstance(zone_id, str) or not zone_id.strip() or len(zone_id) > 128:
            raise ValueError("zone_id must contain 1 to 128 characters")
        if "\x00" in zone_id or zone_id.startswith("--"):
            raise ValueError("zone_id contains an invalid value")

        gsd = self.parse_finite_number(
            payload.get("gsd", 0.20), "gsd", allow_zero=False
        )
        rate_threshold = self.parse_finite_number(
            payload.get("rate_threshold", 0.05),
            "rate_threshold",
            allow_zero=True,
        )
        stem, extension = sanitize_upload_name(filename)

        encoded_image = image_base64
        if encoded_image.startswith("data:"):
            header, separator, encoded_image = encoded_image.partition(",")
            if not separator or ";base64" not in header.lower():
                raise ValueError("Image data URI must use base64 encoding")
        try:
            image_bytes = base64.b64decode(encoded_image, validate=True)
        except (ValueError, base64.binascii.Error) as error:
            raise ValueError("image_base64 is not valid base64 data") from error
        if not image_bytes:
            raise ValueError("Uploaded image is empty")

        upload_path = write_upload(stem, extension, image_bytes)
        database_path = get_database_path()
        command = [
            EXECUTABLE,
            "--source",
            upload_path,
            "--zone",
            zone_id,
            "--gsd",
            format(gsd, ".12g"),
            "--rate-threshold",
            format(rate_threshold, ".12g"),
            "--db",
            database_path,
            "--no-gui",
        ]

        try:
            lock = acquire_analysis_lock()
        except TimeoutError as error:
            self.send_json(503, {"status": "error", "error": str(error)})
            return

        try:
            try:
                process = subprocess.run(
                    command,
                    cwd=RUNTIME_ROOT,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    timeout=120,
                    shell=False,
                    check=False,
                )
            except subprocess.TimeoutExpired as error:
                stdout = error.stdout or ""
                stderr = error.stderr or ""
                if isinstance(stdout, bytes):
                    stdout = stdout.decode("utf-8", errors="replace")
                if isinstance(stderr, bytes):
                    stderr = stderr.decode("utf-8", errors="replace")
                self.send_json(
                    504,
                    {
                        "status": "error",
                        "error": "C++ analysis timed out after 120 seconds",
                        "cli_output": stdout + stderr,
                    },
                )
                return

            cli_output = process.stdout + process.stderr
            if process.returncode != 0:
                self.send_json(
                    500,
                    {
                        "status": "error",
                        "error": "C++ analysis failed",
                        "cli_output": cli_output,
                    },
                )
                return

            output_path = os.path.join(RUNTIME_ROOT, "output_shm.jpg")
            if not os.path.isfile(output_path):
                self.send_json(
                    500,
                    {
                        "status": "error",
                        "error": "C++ analysis did not create output_shm.jpg",
                        "cli_output": cli_output,
                    },
                )
                return

            shutil.copyfile(upload_path, LATEST_INPUT_PATH)
            shutil.copyfile(output_path, LATEST_OUTPUT_PATH)
            record = latest_record_for_zone(database_path, zone_id)
        except (OSError, sqlite3.Error) as error:
            self.send_json(
                500,
                {
                    "status": "error",
                    "error": "Analysis result could not be saved or read: " + str(error),
                    "cli_output": locals().get("cli_output", ""),
                },
            )
            return
        finally:
            release_analysis_lock(lock)

        if record is None:
            self.send_json(
                500,
                {
                    "status": "error",
                    "error": "C++ analysis completed but no matching database record was found",
                    "cli_output": cli_output,
                },
            )
            return

        cache_key = str(int(time.time() * 1000))
        self.send_json(
            200,
            {
                "status": "ok",
                "record": record,
                "input_url": "/latest_input.jpg?t=" + cache_key,
                "output_url": "/latest_output.jpg?t=" + cache_key,
                "cli_output": cli_output,
            },
        )

    def serve_static_file(self, url_path):
        relative_path = unquote(url_path).lstrip("/")
        if not relative_path:
            relative_path = "index.html"
        requested_path = os.path.abspath(os.path.join(WEB_ROOT, relative_path))
        try:
            root = os.path.normcase(os.path.abspath(WEB_ROOT))
            candidate = os.path.normcase(requested_path)
            if os.path.commonpath((root, candidate)) != root:
                self.send_json(403, {"status": "error", "error": "Forbidden"})
                return
        except ValueError:
            self.send_json(403, {"status": "error", "error": "Forbidden"})
            return
        if not os.path.isfile(requested_path):
            self.send_json(404, {"status": "error", "error": "File not found"})
            return

        extension = os.path.splitext(requested_path)[1].lower()
        content_type = CONTENT_TYPES.get(extension, "application/octet-stream")
        basename = os.path.basename(requested_path).lower()
        if basename in {"latest_input.jpg", "latest_output.jpg"}:
            cache_control = "no-store"
        elif basename.startswith("dam-hero-bg."):
            cache_control = "public, max-age=86400"
        else:
            cache_control = "no-cache"
        try:
            with open(requested_path, "rb") as file_handle:
                body = file_handle.read()
        except OSError as error:
            self.send_json(500, {"status": "error", "error": str(error)})
            return
        self.send_bytes(
            200, content_type, body, {"Cache-Control": cache_control}
        )

    def serve_latest_image(self, image_path):
        if not os.path.isfile(image_path):
            self.send_json(404, {"status": "error", "error": "Image not found"})
            return
        try:
            with open(image_path, "rb") as file_handle:
                body = file_handle.read()
        except OSError as error:
            self.send_json(500, {"status": "error", "error": str(error)})
            return
        self.send_bytes(
            200,
            "image/jpeg",
            body,
            {"Cache-Control": "no-store"},
        )


def main():
    if EXECUTABLE is None:
        raise RuntimeError(
            "DamCrackSHM executable not found. Checked: "
            + ", ".join(EXECUTABLE_CANDIDATES)
        )
    if not os.path.isdir(WEB_ROOT):
        raise RuntimeError("Web directory not found: " + WEB_ROOT)
    for directory in (RUNTIME_ROOT, DATA_ROOT, UPLOADS_ROOT):
        os.makedirs(os.path.realpath(directory), exist_ok=True)

    port = int(os.environ.get("PORT", 80 if os.environ.get("VERCEL") else 8000))
    server = ThreadingHTTPServer(("0.0.0.0", port), DashboardHandler)
    server.daemon_threads = True
    print("DamCrackSHM dashboard listening on 0.0.0.0:{}".format(port), flush=True)
    print("Local URL: http://127.0.0.1:{}".format(port), flush=True)
    print("Database: " + get_database_path(), flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nStopping DamCrackSHM dashboard.", flush=True)
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
