FROM python:3.12-slim
WORKDIR /app
COPY server/requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt gunicorn
COPY server/ ./server/
COPY docs/ ./docs/
WORKDIR /app/server
RUN useradd -r openpatch && mkdir -p instance && chown openpatch instance
USER openpatch
ENV TRUST_PROXY=true
EXPOSE 8000
CMD ["gunicorn", "-w", "2", "-b", "0.0.0.0:8000", "run:app"]
