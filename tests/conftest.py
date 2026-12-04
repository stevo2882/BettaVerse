import pytest
from fastapi.testclient import TestClient


@pytest.fixture
def client(tmp_path, monkeypatch):
    monkeypatch.setenv("AQUARIUM_DB", str(tmp_path / "test.db"))
    from app.main import create_app
    return TestClient(create_app())


@pytest.fixture
def tank_id(client):
    return client.post("/tanks", json={"name": "Betta Tank", "volume_gallons": 5}).json()["id"]
