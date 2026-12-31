use serde::de::DeserializeOwned;
use serde::Deserialize;
use std::error::Error;
use std::process::ExitCode;
use std::time::Duration;
use url::Url;

#[derive(Deserialize)]
struct Found {
    #[serde(default)]
    results: Vec<Place>,
}

#[derive(Deserialize)]
struct Place {
    name: String,
    latitude: f64,
    longitude: f64,
    admin1: Option<String>,
    country: Option<String>,
    #[serde(default)]
    postcodes: Vec<String>,
}

#[derive(Deserialize)]
struct Forecast {
    daily: Daily,
}

#[derive(Deserialize)]
struct Daily {
    time: Vec<String>,
    weather_code: Vec<i64>,
    temperature_2m_max: Vec<f64>,
    temperature_2m_min: Vec<f64>,
    precipitation_probability_max: Vec<Option<i64>>,
}

const DAYS: u32 = 5;

fn get<T: DeserializeOwned>(url: &Url) -> Result<T, Box<dyn Error>> {
    Ok(ureq::get(url.as_str()).timeout(Duration::from_secs(15)).call()?.into_json()?)
}

fn is_zip(place: &str) -> bool {
    place.len() == 5 && place.bytes().all(|b| b.is_ascii_digit())
}

fn find(wanted: &str) -> Result<Place, Box<dyn Error>> {
    let mut parts = wanted.split(',').map(str::trim);
    let name = parts.next().unwrap_or("");
    let region = parts.next().unwrap_or("").to_lowercase();
    let mut url = Url::parse("https://geocoding-api.open-meteo.com/v1/search?count=20&language=en&format=json")?;
    url.query_pairs_mut().append_pair("name", name);
    if is_zip(wanted) {
        url.query_pairs_mut().append_pair("countryCode", "US");
    }
    let place = get::<Found>(&url)?.results.into_iter().find(|p| {
        let right_zip = !is_zip(wanted) || p.postcodes.iter().any(|c| c == wanted);
        let mut names = [&p.admin1, &p.country].into_iter().flatten();
        right_zip && (region.is_empty() || names.any(|n| n.to_lowercase() == region))
    });
    place.ok_or_else(|| format!("no place found for {wanted}").into())
}

fn sky(code: i64) -> &'static str {
    match code {
        0 => "clear",
        1..=3 => "cloudy",
        45 | 48 => "fog",
        51..=57 => "drizzle",
        61..=67 | 80..=82 => "rain",
        71..=77 | 85 | 86 => "snow",
        95..=99 => "thunderstorms",
        _ => "unknown",
    }
}

fn report(wanted: &str) -> Result<(), Box<dyn Error>> {
    let place = find(wanted)?;
    let url = Url::parse(&format!(
        "https://api.open-meteo.com/v1/forecast?latitude={:.4}&longitude={:.4}\
         &daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max\
         &temperature_unit=fahrenheit&timezone=auto&forecast_days={DAYS}",
        place.latitude, place.longitude
    ))?;
    let daily = get::<Forecast>(&url)?.daily;
    match place.admin1.or(place.country) {
        Some(region) if region != place.name => println!("{}, {region}", place.name),
        _ => println!("{}", place.name),
    }
    let temperatures = daily.temperature_2m_min.iter().zip(&daily.temperature_2m_max);
    let rest = daily.weather_code.iter().zip(&daily.precipitation_probability_max);
    for ((date, (low, high)), (code, rain)) in daily.time.iter().zip(temperatures).zip(rest) {
        let chance = rain.map_or(String::new(), |r| format!(", {r}% chance of rain or snow"));
        println!("{date}  {low:.0} to {high:.0} F, {}{chance}", sky(*code));
    }
    Ok(())
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let wanted = args.join(" ");
    if wanted.trim().is_empty() {
        eprintln!("give a city or a ZIP code");
        return ExitCode::from(2);
    }
    match report(wanted.trim()) {
        Ok(()) => ExitCode::SUCCESS,
        Err(problem) => {
            eprintln!("{problem}");
            ExitCode::FAILURE
        }
    }
}
