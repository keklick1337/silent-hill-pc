# The relay agent image: Python's standard library only (docs/coop/relay.md). Built by compose.yaml beside it.
FROM python:3.14-slim
# The agent runs as the same user as coturn's image (nobody), so coturn can read the secret file of mode 0600.
RUN mkdir -p /var/lib/shrelay /run/shrelay && chown 65534:65534 /var/lib/shrelay /run/shrelay
COPY agent.py /app/agent.py
USER 65534:65534
ENV SH_RELAY_STATE=/var/lib/shrelay/relay-state.json SH_RELAY_SECRET_FILE=/run/shrelay/turn-secret \
    PYTHONUNBUFFERED=1 PYTHONDONTWRITEBYTECODE=1
ENTRYPOINT ["python", "/app/agent.py"]
