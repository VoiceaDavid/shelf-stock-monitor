# Shelf simulator: a fake ESP32 shelf node for tests and demos.
FROM python:3.12-slim
RUN pip install --no-cache-dir paho-mqtt==2.1.*
WORKDIR /sim
COPY simulator.py .
# Run as a normal user, not root.
RUN useradd --create-home sim
USER sim
ENTRYPOINT ["python", "-u", "simulator.py"]
