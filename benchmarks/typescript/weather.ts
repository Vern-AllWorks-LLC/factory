interface Place {
  name: string;
  latitude: number;
  longitude: number;
  admin1?: string;
  country?: string;
  postcodes?: string[];
}

interface Daily {
  time: string[];
  weather_code: number[];
  temperature_2m_max: number[];
  temperature_2m_min: number[];
  precipitation_probability_max: (number | null)[];
}

const days = 5;
const isZip = (place: string): boolean => /^[0-9]{5}$/.test(place);

async function get<T>(url: string): Promise<T> {
  const reply = await fetch(url, { signal: AbortSignal.timeout(15000), redirect: "manual" });
  if (reply.status !== 200) throw new Error(`the weather service answered with status ${reply.status}`);
  return (await reply.json()) as T;
}

async function find(wanted: string): Promise<Place> {
  const [name = "", region = ""] = wanted.split(",").map((part) => part.trim());
  const query = new URLSearchParams({ count: "20", language: "en", format: "json", name });
  if (isZip(wanted)) query.set("countryCode", "US");
  const answer = await get<{ results?: Place[] }>(`https://geocoding-api.open-meteo.com/v1/search?${query}`);
  const place = answer.results?.find((p) => {
    const rightZip = !isZip(wanted) || p.postcodes?.includes(wanted);
    return rightZip && (!region || [p.admin1, p.country].some((n) => n?.toLowerCase() === region.toLowerCase()));
  });
  if (!place) throw new Error(`no place found for ${wanted}`);
  return place;
}

function sky(code: number): string {
  if (code === 0) return "clear";
  if (code >= 1 && code <= 3) return "cloudy";
  if (code === 45 || code === 48) return "fog";
  if (code >= 51 && code <= 57) return "drizzle";
  if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return "rain";
  if ((code >= 71 && code <= 77) || code === 85 || code === 86) return "snow";
  return code >= 95 && code <= 99 ? "thunderstorms" : "unknown";
}

async function report(wanted: string): Promise<string[]> {
  const place = await find(wanted);
  const url =
    `https://api.open-meteo.com/v1/forecast?latitude=${place.latitude.toFixed(4)}&longitude=${place.longitude.toFixed(4)}` +
    "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max" +
    `&temperature_unit=fahrenheit&timezone=auto&forecast_days=${days}`;
  const { daily } = await get<{ daily: Daily }>(url);
  const region = place.admin1 ?? place.country ?? "";
  const lines = [region === "" || region === place.name ? place.name : `${place.name}, ${region}`];
  daily.time.forEach((date, i) => {
    const [low, high] = [daily.temperature_2m_min[i]!.toFixed(0), daily.temperature_2m_max[i]!.toFixed(0)];
    const rain = daily.precipitation_probability_max[i];
    const chance = rain == null ? "" : `, ${rain}% chance of rain or snow`;
    lines.push(`${date}  ${low} to ${high} F, ${sky(daily.weather_code[i]!)}${chance}`);
  });
  return lines;
}

const wanted = process.argv.slice(2).join(" ").trim();
if (!wanted) {
  console.error("give a city or a ZIP code");
  process.exitCode = 2;
} else {
  try {
    console.log((await report(wanted)).join("\n"));
  } catch (problem) {
    console.error((problem as Error).message);
    process.exitCode = 1;
  }
}
