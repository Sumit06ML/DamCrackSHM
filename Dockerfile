FROM python:3.11-slim

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        build-essential \
        cmake \
        libopencv-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app

RUN mkdir -p /tmp/damcrackshm \
    && ln -s /tmp/damcrackshm /app/data

COPY CMakeLists.txt ./
COPY include/ ./include/
COPY src/ ./src/
COPY tests/ ./tests/
COPY third_party/ ./third_party/
COPY models/ ./models/
COPY test_images/ ./test_images/
COPY web/ ./web/
COPY web_server.py ./

RUN cmake -B build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build -j"$(nproc)"

EXPOSE 80

CMD ["python3", "web_server.py"]
