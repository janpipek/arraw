"""Spots in Python: the value types, the Photo edits, persistence, rendering and parity with the
command line (ADR 058, section 9)."""

import math
import shutil
import subprocess

import json

import numpy as np
import pytest

import arraw

CLONE = arraw.SpotMode.CLONE
HEAL = arraw.SpotMode.HEAL


@pytest.fixture
def photo(dng):
    return arraw.open(dng, sidecar=False)


def rendered(p, **kwargs):
    return arraw.develop(p, **kwargs).pixels


def cloned(p):
    """A clone with a horizontal offset: the fixture is a horizontal ramp, so it shows."""
    return p.add_spot((0.25, 0.5), (0.75, 0.5), radius=0.1, mode=CLONE)


# ---- the value types -------------------------------------------------------------------------


def test_spot_defaults():
    spot = arraw.Spot()
    assert spot.id == 0
    assert spot.destination == (0.5, 0.5)
    assert spot.source == (0.5, 0.5)
    assert spot.radius == 0.02
    assert spot.feather == 0.5
    assert spot.mode == HEAL


def test_the_constructor_is_keyword_only():
    with pytest.raises(TypeError):
        arraw.Spot(1, (0.1, 0.1), (0.2, 0.2))
    assert arraw.Spot(radius=0.03).radius == 0.03


def test_values_are_frozen_hashable_and_compare_by_value():
    spot = arraw.Spot(destination=(0.1, 0.2), source=(0.3, 0.4), radius=0.05)
    with pytest.raises(AttributeError):
        spot.radius = 0.1
    assert spot == arraw.Spot(destination=(0.1, 0.2), source=(0.3, 0.4), radius=0.05)
    assert spot != spot.replace(feather=0.25)
    assert hash(spot) == hash(arraw.Spot(destination=(0.1, 0.2), source=(0.3, 0.4), radius=0.05))
    assert spot.replace(mode=CLONE).mode == CLONE
    assert repr(arraw.Spot()).startswith("Spot(id=0, destination=(0.5, 0.5)")
    assert CLONE != HEAL


def test_values_refuse_the_wrong_types():
    for bad in [(0.5,), (0.1, 0.2, 0.3), "ab", (True, 0.5), 3]:
        with pytest.raises(TypeError):
            arraw.Spot(destination=bad)
    with pytest.raises(TypeError):
        arraw.Spot(mode=1)
    for bad in [True, -1, 2**32]:
        with pytest.raises(TypeError):
            arraw.Spot(id=bad)


# ---- the state -------------------------------------------------------------------------------


def test_state_spots_and_the_counter():
    state = arraw.DevelopState()
    assert state.spots == ()
    assert state.next_spot_id == 1
    state = arraw.DevelopState(spots=[arraw.Spot(id=5), arraw.Spot(id=2)])
    assert isinstance(state.spots, tuple)
    assert state.next_spot_id == 6
    assert state.replace(next_spot_id=3).next_spot_id == 6


def test_hash_and_equality_account_for_spots():
    spotted = arraw.DevelopState(spots=[arraw.Spot(id=1)])
    assert spotted != arraw.DevelopState()
    assert hash(spotted) == hash(arraw.DevelopState(spots=[arraw.Spot(id=1)]))


# ---- Photo.add_spot ----------------------------------------------------------------------------


def test_add_spot_appends_and_leaves_the_original(photo):
    one = photo.add_spot((0.2, 0.3), (0.4, 0.3))
    assert photo.spots == ()
    assert one is not photo
    assert len(one.spots) == 1
    assert one.spots == one.state.spots
    spot = one.spots[-1]
    assert (spot.id, spot.destination, spot.source) == (1, (0.2, 0.3), (0.4, 0.3))
    assert (spot.radius, spot.feather, spot.mode) == (0.02, 0.5, HEAL)
    three = one.add_spot((0.5, 0.5), (0.6, 0.5)).add_spot((0.7, 0.5), (0.8, 0.5))
    assert [s.id for s in three.spots] == [1, 2, 3]
    assert three.state.next_spot_id == 4


def test_add_spot_clamps(photo):
    spot = photo.add_spot((2.0, -1.0), (0.5, 0.5), radius=5, feather=-1).spots[0]
    assert spot.destination == (1.0, 0.0)
    assert spot.radius == 0.1
    assert spot.feather == 0.0


def test_add_spot_refuses_bad_values(photo):
    with pytest.raises(ValueError):
        photo.add_spot((math.nan, 0.5), (0.5, 0.5))
    with pytest.raises(ValueError):
        photo.add_spot((0.5, 0.5), (0.5, 0.5), radius=math.nan)
    with pytest.raises(TypeError):
        photo.add_spot((0.5, 0.5), (0.5, 0.5), radius=True)
    with pytest.raises(TypeError):
        photo.add_spot((0.5, 0.5), (0.5, 0.5), mode=1)
    with pytest.raises(TypeError):
        photo.add_spot((0.5, 0.5), (0.5, 0.5), bogus=1)


def test_at_most_64_spots(photo):
    full = photo
    for i in range(64):
        full = full.add_spot((0.5, 0.5), (0.6, 0.5))
    assert len(full.spots) == 64
    with pytest.raises(ValueError):
        full.add_spot((0.5, 0.5), (0.6, 0.5))
    again = full.without_spot(3).add_spot((0.5, 0.5), (0.6, 0.5))
    assert again.spots[-1].id == 65


# ---- with_spot and without_spot -----------------------------------------------------------------


@pytest.fixture
def two(photo):
    return photo.add_spot((0.2, 0.3), (0.4, 0.3)).add_spot((0.6, 0.7), (0.8, 0.7), mode=CLONE)


def test_with_spot_changes_each_field_and_keeps_the_rest(two):
    first = two.spots[0]
    changed = two.with_spot(first.id, destination=(0.1, 0.1))
    assert changed.spots[0] == first.replace(destination=(0.1, 0.1))
    assert changed.spots[1] == two.spots[1]
    assert two.with_spot(1, source=(0.9, 0.9)).spots[0].source == (0.9, 0.9)
    assert two.with_spot(1, radius=0.05).spots[0].radius == 0.05
    assert two.with_spot(1, feather=0.25).spots[0].feather == 0.25
    assert two.with_spot(1, mode=CLONE).spots[0].mode == CLONE
    multi = two.with_spot(1, radius=9, feather=0.0)
    assert (multi.spots[0].radius, multi.spots[0].feather) == (0.1, 0.0)
    assert [s.id for s in multi.spots] == [1, 2]


def test_with_spot_refusals(two):
    with pytest.raises(ValueError):
        two.with_spot(99, radius=0.05)
    with pytest.raises(TypeError):
        two.with_spot(1, id=5)
    with pytest.raises(TypeError):
        two.with_spot(1, bogus=1)
    with pytest.raises(TypeError):
        two.with_spot(1, mode=0)
    with pytest.raises(ValueError):
        two.with_spot(1, radius=0.05, feather=math.nan)
    assert two.spots[0].radius == 0.02


def test_without_spot_removes_and_never_reuses_the_id(two):
    only = two.without_spot(1)
    assert only.spots == (two.spots[1],)
    assert only.state.next_spot_id == 3
    assert only.add_spot((0.5, 0.5), (0.6, 0.5)).spots[-1].id == 3
    with pytest.raises(ValueError):
        only.without_spot(1)
    with pytest.raises(TypeError):
        only.without_spot("1")


def test_other_photograph_edits_keep_the_spots(two):
    assert two.edited(exposure=0.4).spots == two.spots
    assert two.with_(exposure=0.4).spots == two.spots
    assert two.with_(rating=3).spots == two.spots


def test_describe_change_is_about_settings(two):
    changed = two.with_spot(1, radius=0.05)
    assert arraw.describe_change(two.state, changed.state).keys == []


# ---- persistence -------------------------------------------------------------------------------


def test_sidecar_round_trip(dng, tmp_path):
    work = tmp_path / "shot.dng"
    shutil.copy(dng, work)
    spotted = (
        arraw.open(work, sidecar=False)
        .add_spot((0.2, 0.3), (0.4, 0.3))
        .add_spot((0.6, 0.7), (0.8, 0.7), radius=0.05, feather=0.25, mode=CLONE)
        .without_spot(1)
        .add_spot((0.1, 0.9), (0.2, 0.9))
    )
    arraw.write_sidecar(spotted)
    again = arraw.open(work)
    assert again.spots == spotted.spots
    assert again.state.next_spot_id == spotted.state.next_spot_id == 4
    assert [s.id for s in again.spots] == [2, 3]
    assert "spots" not in again.state.settings.to_json()


# ---- rendering ---------------------------------------------------------------------------------


def test_a_clone_changes_its_disc_only(photo):
    plain = rendered(photo)
    spotted = rendered(cloned(photo))
    assert spotted.shape == plain.shape
    assert np.array_equal(spotted[:, 13:], plain[:, 13:])
    assert np.array_equal(spotted[:, :4], plain[:, :4])
    assert (spotted[12, 8, :3] > plain[12, 8, :3]).all()


def test_heal_on_a_ramp_changes_almost_nothing(photo):
    plain = rendered(photo).astype(np.float64)
    clone = rendered(cloned(photo)).astype(np.float64)
    heal = rendered(photo.add_spot((0.25, 0.5), (0.75, 0.5), radius=0.1, mode=HEAL)).astype(
        np.float64)
    assert np.abs(heal - plain).max() < np.abs(clone - plain).max() / 10


def test_spots_render_at_a_reduced_size(photo):
    spotted = rendered(cloned(photo), size=16)
    plain = rendered(photo, size=16)
    assert spotted.shape == plain.shape
    assert not np.array_equal(spotted, plain)


def test_sample_reads_the_spots(photo):
    image = photo.load()
    a = arraw.sample(image, arraw.Tap.CURVE_INPUT, photo.state).pixels
    b = arraw.sample(image, arraw.Tap.CURVE_INPUT, cloned(photo).state).pixels
    assert not np.array_equal(a, b)


def test_a_state_with_a_degenerate_spot_is_refused(photo):
    state = arraw.DevelopState(
        spots=[arraw.Spot(id=1, destination=(0.25, 0.5), source=(0.75, 0.5), radius=0.0)])
    with pytest.raises(ValueError):
        arraw.develop(photo, state)


# ---- parity with the command line --------------------------------------------------------------


def spotted_photo(work):
    return (
        arraw.open(work, sidecar=False)
        .add_spot((0.25, 0.5), (0.75, 0.5), radius=0.1, mode=CLONE)
        .add_spot((0.6, 0.3), (0.4, 0.3), radius=0.05, mode=HEAL)
    )


@pytest.mark.parametrize("resize", [None, "20"])
@pytest.mark.parametrize("fixture", ["dng", "rotated_dng"])
def test_python_matches_cli_export_of_a_sidecar_with_spots(request, cli, tmp_path, fixture, resize):
    source = request.getfixturevalue(fixture)
    work = tmp_path / source.name
    shutil.copy(source, work)
    photo = spotted_photo(work)
    arraw.write_sidecar(photo)

    reopened = arraw.open(work)
    assert reopened.spots == photo.spots
    size = None if resize is None else int(resize)
    py_out = tmp_path / "py.tif"
    arraw.save(arraw.develop(reopened, size=size), py_out, bit_depth=16)

    outdir = tmp_path / "cli"
    outdir.mkdir()
    flags = ["--resize", resize] if resize else []
    result = subprocess.run(
        [str(cli), "export", "--quiet", "--device", "cpu", "--format", "tiff", "--bit-depth", "16",
         "-o", str(outdir), *flags, str(work)],
        capture_output=True, text=True, timeout=120,
    )
    assert result.returncode == 0, result.stderr
    (cli_out,) = list(outdir.iterdir())

    py_px = arraw.load(py_out).pixels.astype(np.int64)
    cli_px = arraw.load(cli_out).pixels.astype(np.int64)
    assert py_px.shape == cli_px.shape
    assert np.array_equal(py_px, cli_px)
    plain = arraw.develop(arraw.open(work, sidecar=False), size=size).pixels.astype(np.int64)
    assert np.abs(py_px - plain).max() > 100


def test_the_cli_info_counts_the_spots_python_wrote(cli, tmp_path, dng):
    work = tmp_path / "shot.dng"
    shutil.copy(dng, work)
    arraw.write_sidecar(spotted_photo(work))
    text = subprocess.run([str(cli), "info", str(work)], capture_output=True, text=True,
                          timeout=60)
    assert text.returncode == 0, text.stderr
    assert "  spots: 2" in text.stdout
    result = subprocess.run([str(cli), "info", "--json", str(work)], capture_output=True,
                            text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    file = json.loads(result.stdout)["files"][0]
    assert file["spotCount"] == 2
    assert "spots" not in file
