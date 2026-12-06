# DamCrackSHM Offline Dashboard

The dashboard uses Python's standard library and a self-contained HTML/CSS/JavaScript frontend. It invokes the existing Release C++ executable and reads/writes the local SQLite inspection database.

From `D:\DamCrackSHM`, run:

```powershell
python web_server.py
```

Then open `http://127.0.0.1:8000` in a browser. Upload a JPG, JPEG, PNG, or BMP image, choose its zone and GSD scale, and select **Run C++ SHM Analysis**. Analysis uploads are stored in `uploads\`; inspection history and CSV export use `data\dam_inspections.db` when present, otherwise `dam_inspections.db` in the project root.

Stop the server with `Ctrl+C`. No package installation or internet access is required.
