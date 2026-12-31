import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashMap;
import java.util.Map;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;

class Words {
    static boolean isLetter(char c) {
        return (c >= 'a' && c <= 'z') || c == '\'' || c > 0xbf;
    }

    static void count(String text, Map<String, Integer> counts) {
        var word = new StringBuilder();
        for (int i = 0; i <= text.length(); i++) {
            char c = i < text.length() ? text.charAt(i) : ' ';
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            if (isLetter(c)) {
                word.append(c);
            } else if (!word.isEmpty()) {
                counts.merge(word.toString(), 1, Integer::sum);
                word.setLength(0);
            }
        }
    }

    public static void main(String[] args) throws InterruptedException {
        var counts = new HashMap<String, Integer>();
        int status = 0;
        try (var pool = Executors.newVirtualThreadPerTaskExecutor()) {
            var pages = new ArrayList<Future<String>>();
            for (String name : args) pages.add(pool.submit(() -> Files.readString(Path.of(name))));
            for (var page : pages) {
                try {
                    count(page.get(), counts);
                } catch (ExecutionException problem) {
                    System.err.println(problem.getCause());
                    status = 1;
                }
            }
        }
        counts.entrySet().stream()
                .sorted(Map.Entry.<String, Integer>comparingByValue(Comparator.reverseOrder()).thenComparing(Map.Entry.comparingByKey()))
                .limit(10)
                .forEach(e -> System.out.println(e.getValue() + " " + e.getKey()));
        System.exit(status);
    }
}
