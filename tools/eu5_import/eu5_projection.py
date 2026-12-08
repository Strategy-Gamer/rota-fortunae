"""The EU5 map's projection: Gall stereographic over the whole width, for a map of any size scaled from it."""
import numpy as np

EARTH_M = 6_371_000.0
EQUATOR_FROM_BOTTOM = 3340 / 8192  # default.map's equator_y, as a share of the map's height
PRIME_MERIDIAN = 7695.4 / 16384    # share of the width; measured from known places (median miss 11 px)


def wrap180(d):
    return (d + 180) % 360 - 180


def _gall(W, H):
    r = W * np.sqrt(2) / (2 * np.pi)  # x = r * lon / sqrt(2) spans the width
    return r * (1 + np.sqrt(2) / 2), H * (1 - EQUATOR_FROM_BOTTOM)


def lat_lon(x, y, W, H):
    """(lat, lon) in degrees at pixel coordinates (x, y), measured from the top left corner."""
    b, y_eq = _gall(W, H)
    lat = np.degrees(2 * np.arctan((y_eq - np.asarray(y, np.float64)) / b))
    lon = wrap180((np.asarray(x, np.float64) - PRIME_MERIDIAN * W) * 360.0 / W)
    return lat, lon


def pixel_of(lat, lon, W, H):
    """Pixel coordinates (x, y) from the top left corner of (lat, lon) in degrees; x in [0, W)."""
    b, y_eq = _gall(W, H)
    x = (PRIME_MERIDIAN * W + np.asarray(lon, np.float64) * W / 360.0) % W
    y = y_eq - b * np.tan(np.radians(np.asarray(lat, np.float64)) / 2)
    return x, y


def metres_per_pixel(y, W, H):
    """Ground distance of one pixel step in x and in y on row y."""
    b, y_eq = _gall(W, H)
    t = (y_eq - np.asarray(y, np.float64)) / b
    lat = 2 * np.arctan(t)
    return EARTH_M * np.cos(lat) * 2 * np.pi / W, EARTH_M * 2 / (b * (1 + t * t))
