---
title: DamCrackSHM
emoji: 🏗️
colorFrom: blue
colorTo: indigo
sdk: docker
app_port: 7860
pinned: false
---

# DamCrackSHM

Offline-capable dam crack classification and structural health monitoring dashboard. Hugging Face Spaces builds the Linux C++17/OpenCV executable from the included `Dockerfile` and serves the dashboard on port 7860.

For local Windows use, from `D:\DamCrackSHM` run `python web_server.py` and open `http://127.0.0.1:8000`. The existing MSVC Release executable and OpenCV DLL-copy setup remain in use.
