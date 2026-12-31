import com.google.gson.GsonBuilder;
import com.google.gson.JsonParseException;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

class Todo {
    record Task(String title, boolean done) {}

    static final Path STORE = Path.of("todo.json");

    static List<Task> act(String[] args) throws IOException {
        var gson = new GsonBuilder().disableHtmlEscaping().create();
        var tasks = new ArrayList<Task>();
        if (Files.exists(STORE)) tasks.addAll(Arrays.asList(gson.fromJson(Files.readString(STORE), Task[].class)));
        switch (args.length > 0 ? args[0] : "list") {
            case "list" -> {
                return tasks;
            }
            case "add" -> {
                String title = String.join(" ", Arrays.copyOfRange(args, 1, args.length)).strip();
                if (title.isEmpty()) throw new IllegalArgumentException("say what is to be done");
                tasks.add(new Task(title, false));
            }
            case "done" -> {
                String number = args.length > 1 ? args[1] : "";
                int n = number.matches("\\d{1,9}") ? Integer.parseInt(number) : 0;
                if (n < 1 || n > tasks.size()) throw new IllegalArgumentException("no task has the number " + number);
                tasks.set(n - 1, new Task(tasks.get(n - 1).title(), true));
            }
            default -> throw new IllegalArgumentException("use add, done or list");
        }
        Files.writeString(STORE, gson.toJson(tasks) + "\n");
        return tasks;
    }

    public static void main(String[] args) {
        try {
            var out = new StringBuilder();
            int number = 0;
            for (Task task : act(args)) out.append(task.done() ? "[x] " : "[ ] ").append(++number).append(". ").append(task.title()).append('\n');
            System.out.print(out);
        } catch (IOException | IllegalArgumentException | JsonParseException problem) {
            System.err.println(problem.getMessage());
            System.exit(1);
        }
    }
}
