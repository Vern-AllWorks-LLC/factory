import java.security.SecureRandom;

class Passwords {
    static final String LETTERS = "abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";

    public static void main(String[] args) {
        int size;
        try {
            size = args.length > 0 ? Integer.parseInt(args[0]) : 20;
        } catch (NumberFormatException e) {
            size = 0;
        }
        if (size < 12 || size > 128) {
            System.err.println("give a length from 12 to 128");
            System.exit(2);
        }
        var random = new SecureRandom();
        var password = new StringBuilder();
        for (int i = 0; i < size; i++) password.append(LETTERS.charAt(random.nextInt(LETTERS.length())));
        System.out.println(password);
    }
}
