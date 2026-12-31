class Bottles {
    static final int MOST = 999;

    static String bottles(int n) {
        return switch (n) {
            case 0 -> "no more bottles of beer";
            case 1 -> "1 bottle of beer";
            default -> n + " bottles of beer";
        };
    }

    static String verse(int n) {
        return bottles(n) + " on the wall, " + bottles(n) + ".\nTake " + (n == 1 ? "it" : "one") + " down and pass it around, " + bottles(n - 1) + " on the wall.\n";
    }

    public static void main(String[] args) {
        int start;
        try {
            start = args.length > 0 ? Integer.parseInt(args[0]) : 99;
        } catch (NumberFormatException e) {
            start = -1;
        }
        if (start < 0 || start > MOST) {
            System.err.println("give a number from 0 to " + MOST);
            System.exit(2);
        }
        var out = new StringBuilder();
        for (int n = start; n > 0; n--) out.append(verse(n)).append('\n');
        out.append("No more bottles of beer on the wall, no more bottles of beer.\n");
        out.append("Go to the store and buy some more, ").append(bottles(start)).append(" on the wall.\n");
        System.out.print(out);
    }
}
