# The master server image (docs/coop/deployment.md). Built by compose.yaml beside it: docker compose up -d --build
FROM python:3.14-slim
RUN useradd --system --home /var/lib/shmaster --create-home shmaster
WORKDIR /app
COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt
COPY shmaster ./shmaster
USER shmaster
ENV SH_MASTER_DB=/var/lib/shmaster/master.sqlite3 SH_MASTER_SECRETS_FILE=/var/lib/shmaster/secrets.env \
    SH_MASTER_HOST=0.0.0.0 SH_MASTER_PORT=22898 PYTHONUNBUFFERED=1 PYTHONDONTWRITEBYTECODE=1
EXPOSE 22898
VOLUME /var/lib/shmaster
CMD ["python", "-m", "shmaster"]
