import json
import sys
import urllib.parse
import urllib.request

DAYS = 5


def get(url: str) -> dict:
    with urllib.request.urlopen(url, timeout=15) as reply:
        return json.load(reply)


def is_zip(place: str) -> bool:
    return len(place) == 5 and place.isascii() and place.isdigit()


def find(wanted: str) -> dict:
    name, _, region = (part.strip() for part in wanted.partition(","))
    query = {"count": 20, "language": "en", "format": "json", "name": name}
    if is_zip(wanted):
        query["countryCode"] = "US"
    answer = get("https://geocoding-api.open-meteo.com/v1/search?" + urllib.parse.urlencode(query))
    for place in answer.get("results", []):
        right_zip = not is_zip(wanted) or wanted in place.get("postcodes", [])
        names = (place.get("admin1", "").lower(), place.get("country", "").lower())
        if right_zip and (not region or region.lower() in names):
            return place
    raise LookupError(f"no place found for {wanted}")


def sky(code: int) -> str:
    if code == 0:
        return "clear"
    if 1 <= code <= 3:
        return "cloudy"
    if code in (45, 48):
        return "fog"
    if 51 <= code <= 57:
        return "drizzle"
    if 61 <= code <= 67 or 80 <= code <= 82:
        return "rain"
    if 71 <= code <= 77 or code in (85, 86):
        return "snow"
    return "thunderstorms" if 95 <= code <= 99 else "unknown"


def report(wanted: str) -> list[str]:
    place = find(wanted)
    query = {
        "latitude": f"{place['latitude']:.4f}",
        "longitude": f"{place['longitude']:.4f}",
        "daily": "weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max",
        "temperature_unit": "fahrenheit",
        "timezone": "auto",
        "forecast_days": DAYS,
    }
    url = "https://api.open-meteo.com/v1/forecast?" + urllib.parse.urlencode(query, safe=",")
    daily = get(url)["daily"]
    region = place.get("admin1") or place.get("country", "")
    lines = [place["name"] if region in ("", place["name"]) else f"{place['name']}, {region}"]
    for date, code, high, low, rain in zip(
        daily["time"],
        daily["weather_code"],
        daily["temperature_2m_max"],
        daily["temperature_2m_min"],
        daily["precipitation_probability_max"],
        strict=True,
    ):
        chance = "" if rain is None else f", {rain}% chance of rain or snow"
        lines.append(f"{date}  {low:.0f} to {high:.0f} F, {sky(code)}{chance}")
    return lines


def main() -> int:
    wanted = " ".join(sys.argv[1:]).strip()
    if not wanted:
        print("give a city or a ZIP code", file=sys.stderr)
        return 2
    try:
        print("\n".join(report(wanted)))
    except (LookupError, ValueError, OSError) as problem:
        print(problem, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
