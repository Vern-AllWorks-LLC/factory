import java.io.IOException;
import java.net.URI;
import java.net.http.HttpClient;
import java.net.http.HttpRequest;
import java.net.http.HttpResponse.BodyHandlers;
import java.time.Duration;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;

class Headlines {
    record Source(String name, String url) {}

    record Story(String title, String link) {}

    static final List<Source> SOURCES = List.of(
            new Source("NPR News", "https://feeds.npr.org/1001/rss.xml"),
            new Source("NPR National", "https://feeds.npr.org/1003/rss.xml"),
            new Source("PBS NewsHour", "https://www.pbs.org/newshour/feeds/rss/headlines"));

    static final HttpClient client = HttpClient.newHttpClient();

    static String between(String text, String open, String close) {
        int from = text.indexOf(open);
        int to = from < 0 ? -1 : text.indexOf(close, from + open.length());
        return to < 0 ? null : text.substring(from + open.length(), to);
    }

    static String content(String xml, String name) {
        String inside = between(xml, "<" + name + ">", "</" + name + ">");
        if (inside == null) return "";
        String raw = between(inside, "<![CDATA[", "]]>");
        // Control characters can do more in a terminal than show.
        return (raw != null ? raw : Html.unescape(inside.strip())).replaceAll("[\\x00-\\x1f\\x7f-\\x9f]", " ").strip();
    }

    static List<Story> gather(String url) throws IOException, InterruptedException {
        var request = HttpRequest.newBuilder(URI.create(url)).timeout(Duration.ofSeconds(15)).build();
        var reply = client.send(request, BodyHandlers.ofString());
        if (reply.statusCode() != 200) throw new IOException("status " + reply.statusCode());
        var stories = new ArrayList<Story>();
        String[] pieces = reply.body().split("<item>");
        for (int i = 1; i < pieces.length; i++) {
            int end = pieces[i].indexOf("</item>");
            if (end < 0) continue;
            String item = pieces[i].substring(0, end);
            var story = new Story(content(item, "title"), content(item, "link"));
            if (!story.title().isEmpty()) stories.add(story);
        }
        return stories;
    }

    static int show(int count) throws InterruptedException {
        var seen = new HashSet<String>();
        int failures = 0;
        try (var pool = Executors.newVirtualThreadPerTaskExecutor()) {
            var pages = new ArrayList<Future<List<Story>>>();
            for (Source source : SOURCES) pages.add(pool.submit(() -> gather(source.url())));
            for (int i = 0; i < pages.size(); i++) {
                System.out.println(SOURCES.get(i).name());
                try {
                    int shown = 0;
                    for (Story story : pages.get(i).get()) {
                        if (shown < count && seen.add(story.title())) {
                            System.out.println("  " + story.title() + "\n    " + story.link());
                            shown++;
                        }
                    }
                } catch (ExecutionException problem) {
                    System.err.println("  " + problem.getCause());
                    failures++;
                }
            }
        }
        return failures == SOURCES.size() ? 1 : 0;
    }

    public static void main(String[] args) throws InterruptedException {
        int count;
        try {
            count = args.length > 0 ? Integer.parseInt(args[0]) : 5;
        } catch (NumberFormatException e) {
            count = 0;
        }
        if (count < 1) {
            System.err.println("give the number of headlines, such as 5");
            System.exit(2);
        }
        System.exit(show(count));
    }
}
