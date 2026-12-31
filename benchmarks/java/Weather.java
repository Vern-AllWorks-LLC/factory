import com.google.gson.Gson;
import com.google.gson.JsonParseException;
import com.google.gson.annotations.SerializedName;
import java.io.IOException;
import java.net.URI;
import java.net.URLEncoder;
import java.net.http.HttpClient;
import java.net.http.HttpRequest;
import java.net.http.HttpResponse.BodyHandlers;
import java.nio.charset.StandardCharsets;
import java.time.Duration;
import java.util.List;

class Weather {
    record Place(String name, double latitude, double longitude, String admin1, String country, List<String> postcodes) {}

    record Places(List<Place> results) {}

    record Daily(
            List<String> time,
            @SerializedName("weather_code") List<Integer> codes,
            @SerializedName("temperature_2m_max") List<Double> highs,
            @SerializedName("temperature_2m_min") List<Double> lows,
            @SerializedName("precipitation_probability_max") List<Integer> rains) {}

    record Forecast(Daily daily) {}

    static final int DAYS = 5;
    static final HttpClient client = HttpClient.newHttpClient();

    static <T> T get(String url, Class<T> type) throws IOException, InterruptedException {
        var request = HttpRequest.newBuilder(URI.create(url)).timeout(Duration.ofSeconds(15)).build();
        var reply = client.send(request, BodyHandlers.ofString());
        if (reply.statusCode() != 200) throw new IOException("the weather service answered with status " + reply.statusCode());
        return new Gson().fromJson(reply.body(), type);
    }

    static boolean isZip(String place) {
        return place.matches("[0-9]{5}");
    }

    static Place find(String wanted) throws IOException, InterruptedException {
        String[] parts = wanted.split(",", 2);
        String region = parts.length > 1 ? parts[1].strip() : "";
        String url = "https://geocoding-api.open-meteo.com/v1/search?count=20&language=en&format=json&name="
                + URLEncoder.encode(parts[0].strip(), StandardCharsets.UTF_8) + (isZip(wanted) ? "&countryCode=US" : "");
        var results = get(url, Places.class).results();
        for (Place p : results == null ? List.<Place>of() : results) {
            boolean rightZip = !isZip(wanted) || (p.postcodes() != null && p.postcodes().contains(wanted));
            if (rightZip && (region.isEmpty() || region.equalsIgnoreCase(p.admin1()) || region.equalsIgnoreCase(p.country()))) return p;
        }
        throw new IOException("no place found for " + wanted);
    }

    static String sky(int code) {
        if (code == 0) return "clear";
        if (code >= 1 && code <= 3) return "cloudy";
        if (code == 45 || code == 48) return "fog";
        if (code >= 51 && code <= 57) return "drizzle";
        if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return "rain";
        if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "snow";
        return code >= 95 && code <= 99 ? "thunderstorms" : "unknown";
    }

    static String report(String wanted) throws IOException, InterruptedException {
        Place place = find(wanted);
        Daily daily = get(String.format("https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
                + "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
                + "&temperature_unit=fahrenheit&timezone=auto&forecast_days=%d", place.latitude(), place.longitude(), DAYS), Forecast.class).daily();
        String region = place.admin1() != null ? place.admin1() : place.country();
        var out = new StringBuilder(region == null || region.equals(place.name()) ? place.name() : place.name() + ", " + region).append('\n');
        for (int i = 0; i < daily.time().size(); i++) {
            Integer rain = daily.rains().get(i);
            out.append(String.format("%s  %.0f to %.0f F, %s%s%n", daily.time().get(i), daily.lows().get(i), daily.highs().get(i),
                    sky(daily.codes().get(i)), rain == null ? "" : ", " + rain + "% chance of rain or snow"));
        }
        return out.toString();
    }

    public static void main(String[] args) throws InterruptedException {
        String wanted = String.join(" ", args).strip();
        if (wanted.isEmpty()) {
            System.err.println("give a city or a ZIP code");
            System.exit(2);
        }
        try {
            System.out.print(report(wanted));
        } catch (IOException | JsonParseException problem) {
            System.err.println(problem.getMessage());
            System.exit(1);
        }
    }
}
