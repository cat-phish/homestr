FROM python:3.12-slim
WORKDIR /app
RUN pip install --no-cache-dir aioesphomeapi==42.4.0
COPY adapter.py ./
CMD ["python", "adapter.py"]
