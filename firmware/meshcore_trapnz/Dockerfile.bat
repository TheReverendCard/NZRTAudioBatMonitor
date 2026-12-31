FROM python:3.12-slim
ENV PYTHONUNBUFFERED=1 PYTHONDONTWRITEBYTECODE=1
WORKDIR /app
RUN python -m pip install --no-cache-dir 'cryptography>=44' 'paho-mqtt>=2,<3'
COPY receiver.py bat_receiver.py bat_mqtt.py tank_history.py gateway_health.py ./
USER 10001:10001
ENTRYPOINT ["python", "/app/bat_receiver.py"]
CMD ["serve", "--config", "/config/bat.json"]
