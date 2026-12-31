import java.io.IOException;
import java.net.URI;
import java.net.http.HttpClient;
import java.net.http.HttpRequest;
import java.net.http.HttpRequest.BodyPublishers;
import java.net.http.HttpResponse;
import java.net.http.HttpResponse.BodyHandlers;
import java.time.Duration;
import java.time.Instant;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.concurrent.Callable;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.Executors;

class Links {
    static final Duration PATIENCE = Duration.ofSeconds(10);
    static final HttpClient client = HttpClient.newHttpClient(); // follows no redirects

    static HttpResponse<String> fetch(String method, String url) throws IOException, InterruptedException {
        var request = HttpRequest.newBuilder(URI.create(url)).method(method, BodyPublishers.noBody()).timeout(PATIENCE).build();
        return client.send(request, BodyHandlers.ofString());
    }

    static List<String> links(String page, String host) {
        var found = new LinkedHashSet<String>();
        String[] pieces = page.split("href=\"");
        for (int i = 1; i < pieces.length; i++) {
            String url = Html.unescape(pieces[i].split("\"", 2)[0]).split("#", 2)[0];
            if (url.startsWith("/") && !url.startsWith("//")) url = host + url;
            if (url.startsWith(host + "/")) found.add(url);
        }
        return new ArrayList<>(found);
    }

    static String judge(String url, Instant deadline) throws InterruptedException {
        if (Instant.now().isAfter(deadline)) return "no answer in time";
        try {
            int status = fetch("HEAD", url).statusCode();
            return status < 400 ? "ok" : "status " + status;
        } catch (IOException | IllegalArgumentException problem) {
            return problem.toString();
        }
    }

    static int check(String page) throws InterruptedException, ExecutionException {
        String body;
        try {
            body = fetch("GET", page).body();
        } catch (IOException | IllegalArgumentException problem) {
            System.err.println(problem);
            return 2;
        }
        var found = links(body, String.join("/", Arrays.asList(page.split("/")).subList(0, 3)));
        Instant deadline = Instant.now().plus(PATIENCE.multipliedBy(6));
        int broken = 0;
        try (var pool = Executors.newFixedThreadPool(8)) {
            var tasks = found.stream().map(url -> (Callable<String>) () -> judge(url, deadline)).toList();
            var verdicts = pool.invokeAll(tasks);
            for (int i = 0; i < found.size(); i++) {
                String verdict = verdicts.get(i).get();
                System.out.println(verdict + "  " + found.get(i));
                if (!verdict.equals("ok")) broken++;
            }
        }
        System.out.println(found.size() + " links, " + broken + " broken");
        return Math.min(broken, 1);
    }

    public static void main(String[] args) throws InterruptedException, ExecutionException {
        System.exit(check(args.length > 0 ? args[0] : ""));
    }
}
