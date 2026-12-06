from pathlib import Path

import cv2
import numpy as np


ROOT = Path(__file__).resolve().parent
IMAGE_DIR = ROOT / "test_images"
OUTPUT_PATH = IMAGE_DIR / "demo_clip.mp4"
FRAME_WIDTH = 640
FRAME_HEIGHT = 480
FPS = 10
FRAMES_PER_IMAGE = 3 * FPS
SUPPORTED_EXTENSIONS = {".jpg", ".jpeg", ".png", ".bmp"}


def resize_frame(image):
    return cv2.resize(image, (FRAME_WIDTH, FRAME_HEIGHT), interpolation=cv2.INTER_AREA)


def make_clean_frame():
    rng = np.random.default_rng(42)
    gray = np.clip(
        185.0 + rng.normal(0.0, 2.0, (FRAME_HEIGHT, FRAME_WIDTH)),
        0,
        255,
    ).astype(np.uint8)
    return cv2.cvtColor(gray, cv2.COLOR_GRAY2BGR)


def main():
    image_paths = sorted(
        path
        for path in IMAGE_DIR.iterdir()
        if path.is_file() and path.suffix.lower() in SUPPORTED_EXTENSIONS
    )
    if not image_paths:
        raise RuntimeError(f"No supported images found in {IMAGE_DIR}")

    frames = []
    for image_path in image_paths:
        image = cv2.imread(str(image_path), cv2.IMREAD_COLOR)
        if image is None:
            raise RuntimeError(f"Could not read image: {image_path}")
        frames.append(resize_frame(image))

    if len(frames) == 1:
        frames.insert(0, make_clean_frame())

    writer = cv2.VideoWriter(
        str(OUTPUT_PATH),
        cv2.VideoWriter_fourcc(*"mp4v"),
        FPS,
        (FRAME_WIDTH, FRAME_HEIGHT),
    )
    if not writer.isOpened():
        raise RuntimeError(f"Could not create MP4 video: {OUTPUT_PATH}")

    try:
        for image in frames:
            for frame_index in range(FRAMES_PER_IMAGE):
                zoom = 1.0 + 0.05 * frame_index / (FRAMES_PER_IMAGE - 1)
                crop_width = max(1, round(FRAME_WIDTH / zoom))
                crop_height = max(1, round(FRAME_HEIGHT / zoom))
                left = (FRAME_WIDTH - crop_width) // 2
                top = (FRAME_HEIGHT - crop_height) // 2
                crop = image[top : top + crop_height, left : left + crop_width]
                writer.write(
                    cv2.resize(
                        crop,
                        (FRAME_WIDTH, FRAME_HEIGHT),
                        interpolation=cv2.INTER_LINEAR,
                    )
                )
    finally:
        writer.release()

    if not OUTPUT_PATH.is_file() or OUTPUT_PATH.stat().st_size == 0:
        raise RuntimeError(f"Video output is missing or empty: {OUTPUT_PATH}")

    print(
        f"Created {OUTPUT_PATH} with {len(frames)} images, "
        f"{len(frames) * FRAMES_PER_IMAGE} frames at {FPS} FPS."
    )


if __name__ == "__main__":
    main()
