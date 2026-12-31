import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;

class Page {
    static String escape(String text) {
        return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("\"", "&quot;").replace("'", "&#39;");
    }

    static String body(String notes) {
        var out = new StringBuilder();
        boolean inList = false;
        for (String block : notes.split("\n", -1)) {
            String line = block.strip();
            boolean item = line.startsWith("- ");
            if (item != inList) out.append(item ? "<ul>\n" : "</ul>\n");
            inList = item;
            if (item) out.append("<li>").append(escape(line.substring(2).strip())).append("</li>\n");
            else if (line.startsWith("# ")) out.append("<h1>").append(escape(line.substring(2).strip())).append("</h1>\n");
            else if (!line.isEmpty()) out.append("<p>").append(escape(line)).append("</p>\n");
        }
        if (inList) out.append("</ul>\n");
        return out.toString();
    }

    public static void main(String[] args) {
        if (args.length != 2) {
            System.err.println("give a text file and the page to write");
            System.exit(2);
        }
        try {
            String notes = Files.readString(Path.of(args[0]));
            String head = "<!DOCTYPE html>\n<html lang=\"en\">\n<meta charset=\"utf-8\">\n<title>" + escape(args[0]) + "</title>\n";
            Files.writeString(Path.of(args[1]), head + body(notes) + "</html>\n");
        } catch (IOException problem) {
            System.err.println(problem);
            System.exit(1);
        }
    }
}
