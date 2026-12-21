# Image with the C++ edge code and the fleet simulator.
#   docker build -t geoedge-fleet .
#   docker run --rm geoedge-fleet --devices 5 --messages 10 --sink stdout
# The default command serves /metrics and /healthz on port 9100 (inside the container only); the HEALTHCHECK needs that
# server, so a run with other arguments reports "unhealthy" unless it passes --metrics-port 9100 --metrics-host 0.0.0.0.
# Base images are pinned by tag; pin by digest (image@sha256:...) once you choose the versions you trust.

FROM debian:bookworm-slim AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends g++ make \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY Makefile ./
COPY include include
COPY src src
# Static libstdc++ so the binary runs on the slim runtime image without the compiler's runtime libraries.
RUN make build/geoedge CXXFLAGS="-O2 -static-libstdc++ -static-libgcc"

FROM python:3.12-slim-bookworm
ENV PYTHONDONTWRITEBYTECODE=1 PYTHONUNBUFFERED=1
WORKDIR /app
COPY cloud/fleet/requirements.txt fleet/requirements.txt
RUN pip install --no-cache-dir -r fleet/requirements.txt
COPY cloud/fleet fleet
COPY --from=build /src/build/geoedge /usr/local/bin/geoedge
RUN useradd --system --uid 10001 --no-create-home geoedge
USER 10001
ENV GEOEDGE_BIN=/usr/local/bin/geoedge
EXPOSE 9100
HEALTHCHECK --interval=30s --timeout=3s --start-period=15s --retries=3 \
  CMD ["python3", "-c", "import urllib.request; urllib.request.urlopen('http://127.0.0.1:9100/healthz', timeout=2)"]
ENTRYPOINT ["python3", "/app/fleet/fleet.py"]
CMD ["--devices", "5", "--messages", "10", "--sink", "stdout", "--metrics-port", "9100", "--metrics-host", "0.0.0.0"]
