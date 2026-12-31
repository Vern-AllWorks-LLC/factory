import java.util.Map;
import java.util.regex.Pattern;

class Html {
    static final Map<String, String> NAMES = Map.of("amp", "&", "lt", "<", "gt", ">", "quot", "\"", "apos", "'", "nbsp", "\u00a0");
    static final Pattern REFERENCE = Pattern.compile("&(?:#(\\d{1,7})|(\\w+));");

    static String unescape(String text) {
        return REFERENCE.matcher(text).replaceAll(m -> {
            String plain = m.group(1) != null ? Character.toString(Integer.parseInt(m.group(1))) : NAMES.getOrDefault(m.group(2), m.group());
            return java.util.regex.Matcher.quoteReplacement(plain);
        });
    }
}
