# DamCrackSHM — Deep Learning-Based Dam Surface Crack Classification & Structural Health Monitoring System

DamCrackSHM classifies concrete dam surface cracks, measures calibrated millimeter-scale crack geometry, and tracks Structural Health Index (SHI) trends across inspections. It brings image-based inspection, mobile camera capture, and zone history into one control room that runs locally, in Docker, or on Render.

[![Live app](https://img.shields.io/badge/Live%20app-Render-46E3B7?logo=render&logoColor=white)](https://damcrackshm.onrender.com)
![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)
![Python](https://img.shields.io/badge/Python-3.11%2B-3776AB?logo=python&logoColor=white)
![Docker](https://img.shields.io/badge/Docker-supported-2496ED?logo=docker&logoColor=white)

## Contents

- [Demo](#demo)
- [Features](#features)
- [How it works](#how-it-works)
- [Prerequisites](#prerequisites)
- [Installation](#installation)
- [Run with Docker](#run-with-docker)
- [Build and run on Windows](#build-and-run-on-windows)
- [Command-line interface](#command-line-interface)
- [HTTP API](#http-api)
- [Configuration](#configuration)
- [Data and deployment notes](#data-and-deployment-notes)
- [Tests](#tests)
- [Troubleshooting](#troubleshooting)

## Demo

Open the [live DamCrackSHM dashboard](https://damcrackshm.onrender.com). On Render's free tier, the service may take about 50–60 seconds to wake after 15 minutes of inactivity. Render's filesystem is ephemeral: SQLite inspection records stored there can be cleared when the service restarts.

There is no dashboard screenshot in the repository yet; a future dashboard capture can be added at `docs/assets/screenshot.png`. The dashboard's local hero background is [`web/dam-hero-bg.jpg`](web/dam-hero-bg.jpg).

## Features

- **Deep-learning classification:** The hybrid PyTorch MobileNetV3 classifier (reported accuracy: 99.85%) is exported to `models/dam_crack_cls.onnx` and executed by the C++17 engine through OpenCV's `cv::dnn`.
- **Calibrated crack geometry:** Converts pixel measurements to millimeters using the Ground Sample Distance (GSD, in mm/px). Morphological skeletonization measures maximum and average width, total crack length, and crack density.
- **Zone-based structural health monitoring:** Calculates an SHI and severity tier, stores inspection history in SQLite (`data/dam_inspections.db` by default), tracks longitudinal changes including width propagation rate (`ΔW/Δt`), raises configurable propagation alerts, and exports CSV reports.
- **Interactive inspection control room:** The self-contained [`web/index.html`](web/index.html) frontend has no CDN dependencies. It includes a light/dark theme toggle, a 3D wireframe dam over a local hero background, a raw/annotated image comparison viewer, an SHI gauge, and a longitudinal trend chart.
- **Live mobile camera inspection:** Uses `getUserMedia` with rear/front camera switching, stops camera tracks when the tab is hidden or closed, and compresses frames in the browser to a maximum 1280 px dimension at JPEG quality 0.85. Sequential auto-monitoring can run every 2, 3, or 5 seconds; a native phone-camera capture fallback is also available. The server sends `Permissions-Policy: camera=(self)`.
- **Docker deployment:** Builds the C++ engine and Python dashboard in the included container. After the image is built, it can run on a Windows machine with Docker Desktop without a local C++ toolchain; the same Dockerfile is used for cloud deployment.

## How it works

1. The dashboard accepts an uploaded image or captures a frame from the device camera.
2. The browser sends the image and inspection settings to the Python standard-library web server.
3. The server invokes the C++17/OpenCV engine, which preprocesses the image, runs ONNX inference, measures crack geometry, computes health metrics, and records the result in SQLite.
4. The dashboard displays the annotated image and updates zone history, alerts, and trend visualizations.

## Prerequisites

### Docker deployment

- Docker Engine (Docker Desktop on Windows or Docker Engine on Linux).
- Internet access for the initial image build if the Python base image or Debian packages are not already cached. The Dockerfile uses `python:3.11-slim` and installs `build-essential`, `cmake`, and `libopencv-dev`.

### Local Windows build

- Windows x64 and Visual Studio Build Tools or Visual Studio with the MSVC C++ workload.
- CMake 3.20 or newer.
- OpenCV development files and runtime DLLs built for MSVC x64. The Windows configuration in [`CMakeLists.txt`](CMakeLists.txt) expects OpenCV at `D:\opencv\build`.
- Python 3.11 or newer to run the web server. The server uses only the Python standard library.

## Installation

Clone the repository:

```bash
git clone https://github.com/Sumit06ML/DamCrackSHM.git
cd DamCrackSHM
```

## Run with Docker

Build the image from the repository root:

```bash
docker build -t damcrackshm .
```

Run it locally, mapping host port 8000 to the container's port 80:

```bash
docker run --rm -e PORT=80 -p 8000:80 damcrackshm
```

Then open `http://localhost:8000`. To retain local inspection records and uploads after removing the container, use named volumes:

```bash
docker run --rm -e PORT=80 -p 8000:80 `
  -v damcrackshm-data:/app/data `
  -v damcrackshm-uploads:/app/uploads `
  damcrackshm
```

The multiline volume example uses PowerShell's backtick continuation. Docker exposes container port 80; the explicit `PORT=80` makes the Python server listen on that port when running locally. Render supplies its own `PORT` value at runtime.

## Build and run on Windows

From an x64 Visual Studio Developer PowerShell (or another shell with the MSVC environment configured), run these commands from the repository root:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
python web_server.py
```

The dashboard listens on `http://127.0.0.1:8000` by default. Keep the web server running and open that URL in a browser. Camera access is available on localhost; remote camera access requires HTTPS and browser permission.

The Windows CMake configuration looks for OpenCV at `D:\opencv\build` and copies the required OpenCV runtime DLLs beside the Release binaries. The web server finds the executable at `build\Release\DamCrackSHM.exe`.

## Command-line interface

The executable accepts image, video, or camera sources. Relative database and CSV paths must remain inside the project workspace.

```powershell
.\build\Release\DamCrackSHM.exe --source test_images\sample_crack.jpg.jpg --zone SPILLWAY_SEC_01 --gsd 0.20 --no-gui
```

The supported options and defaults are:

| Option | Description |
| --- | --- |
| `--source <path\|cam_index>` | Image, video, or camera source. Default: `test_images/sample_crack.jpg`. |
| `--zone <zone_id>` | Inspection zone. Default: `DAM_ZONE_01`. |
| `--gsd <mm_per_px>` | Ground sampling distance. Default: `0.20`. |
| `--rate-threshold <mm/day>` | Width-growth propagation alert threshold. Default: `0.05`. |
| `--timestamp <unix_seconds>` | Override the scan timestamp. |
| `--db <sqlite_path>` | SQLite database path. Default: `data/dam_inspections.db`. |
| `--export-csv <csv_path>` | Export inspections to CSV after scanning; can also export existing records without a new scan. |
| `--log-interval <seconds>` | Routine video logging interval. Default: `2.0`. |
| `--no-gui` | Disable OpenCV display windows. |
| `--help` | Show command-line help. |

The positional form `DamCrackSHM [image_path] [gsd] [--no-gui]` is also supported. Use either positional arguments or the corresponding `--source`/`--gsd` options, not both.

## HTTP API

The dashboard and API are served by [`web_server.py`](web_server.py).

| Method and path | Purpose |
| --- | --- |
| `GET /api/history` | Returns available zone IDs and inspection records. Add `?zone=<zone_id>` to filter records to one zone. |
| `POST /api/analyze` | Runs analysis and returns the saved inspection record plus URLs for the latest input and annotated output images. |
| `GET /api/export-csv` | Downloads the inspection history as `dam_inspections_report.csv`. |
| `GET /latest_input.jpg` | Returns the latest uploaded or captured input image. |
| `GET /latest_output.jpg` | Returns the latest annotated analysis image. |
| `GET /` and other static paths | Serves the dashboard and files from `web/`. |
| `OPTIONS` | Returns the server's CORS preflight response. |

For `POST /api/analyze`, send a JSON object with:

| Field | Type | Required | Default / notes |
| --- | --- | --- | --- |
| `filename` | string | Yes | Non-empty image filename with a `.jpg`, `.jpeg`, `.png`, or `.bmp` extension. |
| `image_base64` | string | Yes | Base64-encoded image bytes; a base64 data URI is also accepted. |
| `zone_id` | string | No | `DAM_ZONE_01`; must contain 1–128 characters. |
| `gsd` | number | No | `0.20` mm/px; must be finite and greater than zero. |
| `rate_threshold` | number | No | `0.05` mm/day; must be finite and non-negative. |

The request body limit is 24 MiB. The history endpoint responds with `zones` and `records`; a successful analysis responds with `status`, `record`, `input_url`, `output_url`, and `cli_output`.

## Configuration

| Environment variable | Behavior |
| --- | --- |
| `PORT` | Listening port. Defaults to `8000`, or `80` when `VERCEL` is set. Docker and Render provide their own port settings; set `PORT=80` for the local Docker command above. |
| `VERCEL` | When non-empty, enables the server's Vercel-specific runtime path and changes the default port to `80`. It is not required for local or Render deployment. |

The dashboard's initial inspection values are zone `SPILLWAY_SEC_01`, GSD `0.20` mm/px, and rate threshold `0.05` mm/day. The API and standalone CLI use `DAM_ZONE_01` as their default zone.

## Data and deployment notes

- The C++ CLI database default is `data/dam_inspections.db`. The web server uses that database location when available and can fall back to `dam_inspections.db` in the project root.
- Local Docker data is stored in `/app/data` and uploaded images in `/app/uploads`; mount volumes there if records and uploads must survive container replacement.
- Render's filesystem is ephemeral. Do not treat SQLite records on the live free-tier deployment as durable backups; records can reset on service restart.
- The camera API requires a secure browser context: HTTPS for deployed sites or localhost for local development. Users must grant camera permission.
- The C++ engine, SQLite database, dashboard server, and frontend run locally; the browser frontend is self-contained and does not fetch JavaScript or stylesheets from a CDN.

## Tests

Run the C++ test suite after configuring and building the Windows project:

```powershell
ctest --test-dir build -C Release --output-on-failure
```

CMake registers `HealthMonitorTests` and `DatabaseManagerTests` when `BUILD_TESTING` is enabled (the default with CTest).

## Troubleshooting

- **The dashboard reports that the executable is missing:** Build the Release target first and confirm `build\Release\DamCrackSHM.exe` exists.
- **CMake cannot find OpenCV:** Install/configure the MSVC x64 OpenCV development package at `D:\opencv\build`, as expected by the Windows configuration in `CMakeLists.txt`.
- **The browser cannot access the camera:** Use `http://localhost:8000` locally or HTTPS when deployed, allow camera permission, and check that another application is not holding the camera.
- **The live app takes a while to load:** The Render free-tier service may be waking after inactivity; allow approximately 50–60 seconds for startup.
