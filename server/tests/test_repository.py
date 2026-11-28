import copy

from app.services import repository as repo
from conftest import SAMPLE


def test_valid_document(app):
    clean, errors = repo.validate_document(SAMPLE, app.config)
    assert not errors and len(clean) == 2 and len(clean[0]["patches"]) == 2


def test_rejects_unknown_schema(app):
    _, errors = repo.validate_document({"schema_version": 99, "games": []}, app.config)
    assert errors and "schema_version" in errors[0]


def test_collects_errors_per_item(app):
    doc = copy.deepcopy(SAMPLE)
    doc["games"][0]["patches"][0]["url"] = "http://127.0.0.1/x.pkg"
    doc["games"][1]["title_id"] = "bad"
    clean, errors = repo.validate_document(doc, app.config)
    assert len(errors) == 2 and len(clean) == 1


def test_duplicates_rejected(app):
    doc = copy.deepcopy(SAMPLE)
    doc["games"].append(copy.deepcopy(doc["games"][0]))
    _, errors = repo.validate_document(doc, app.config)
    assert any("Duplicate" in e for e in errors)


def test_roundtrip(seeded):
    from app.db import get_db
    with seeded.app_context():
        doc = repo.build_document(get_db(), seeded.config)
    assert doc["schema_version"] == 1 and doc["repository"]["url"].startswith("https://repo.test")
    g = next(x for x in doc["games"] if x["title_id"] == "CUSA00000")
    assert {p["version"] for p in g["patches"]} == {"1.01", "1.02"}
    p = next(p for p in g["patches"] if p["version"] == "1.01")
    assert p["mirrors"] == ["https://mirror.example.org/example_patch.pkg"] and p["sha256"] == "a" * 64
