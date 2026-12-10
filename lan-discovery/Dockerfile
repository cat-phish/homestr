FROM python:3.12-slim
WORKDIR /app
RUN pip install --no-cache-dir zeroconf==0.154.0
COPY scan.py ./
CMD ["python", "-u", "scan.py"]
