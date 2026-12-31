import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.security.SecureRandom;

class Guess {
    static int play() throws IOException {
        int number = new SecureRandom().nextInt(1, 101);
        System.out.println("I am thinking of a number from 1 to 100.");
        var in = new BufferedReader(new InputStreamReader(System.in));
        String line;
        for (int tries = 0; tries < 10 && (line = in.readLine()) != null; ) {
            long guess;
            try {
                guess = Long.parseLong(line.strip());
            } catch (NumberFormatException e) {
                System.out.println("That is not a number.");
                continue;
            }
            tries++;
            if (guess == number) {
                System.out.println("Right, after " + tries + "!");
                return 0;
            }
            System.out.println(guess < number ? "Too low." : "Too high.");
            if (tries == 10) System.out.println("It was " + number + ".");
        }
        return 1;
    }

    public static void main(String[] args) throws IOException {
        System.exit(play());
    }
}
