import java.util.Arrays;
import java.util.HashMap;
import java.util.Map;

class Compute {
    static long fib(long n) {
        return n < 2 ? n : fib(n - 1) + fib(n - 2);
    }

    static long longestCollatz(long limit) {
        long best = 0, most = 0;
        for (long start = 1; start < limit; start++) {
            long n = start, length = 1;
            while (n != 1) {
                n = n % 2 == 0 ? n / 2 : 3 * n + 1;
                length++;
            }
            if (length > most) {
                most = length;
                best = start;
            }
        }
        return best;
    }

    static long countPrimes(int limit) {
        boolean[] composite = new boolean[limit];
        long count = 0;
        for (int i = 2; i < limit; i++) {
            if (composite[i]) continue;
            count++;
            for (long multiple = (long) i * i; multiple < limit; multiple += i) composite[(int) multiple] = true;
        }
        return count;
    }

    static long distance(long[] a, long[] b) {
        long[] row = new long[b.length + 1];
        for (int j = 0; j < row.length; j++) row[j] = j;
        for (int i = 0; i < a.length; i++) {
            long left = i + 1, corner = i;
            for (int j = 0; j < b.length; j++) {
                long above = row[j + 1], cost = a[i] == b[j] ? 0 : 1;
                row[j] = left;
                left = Math.min(Math.min(left, above) + 1, corner + cost);
                corner = above;
            }
            row[b.length] = left;
        }
        return row[b.length];
    }

    static long[] letters(int n, long step) {
        long[] out = new long[n];
        for (int i = 0; i < n; i++) out[i] = i * step % 26;
        return out;
    }

    static long products(int n) {
        double[] xs = new double[n];
        for (int i = 0; i < n; i++) xs[i] = i % 10;
        double total = 0;
        for (int k = 0; k < 10; k++)
            for (double x : xs) total += x * x;
        return (long) total;
    }

    static long tally(int n) {
        Map<Long, Long> counts = new HashMap<>();
        long x = 1, most = 0;
        for (int i = 0; i < n; i++) {
            x = x * 16807 % 2147483647;
            counts.merge(x % 1000, 1L, Long::sum);
        }
        for (long count : counts.values()) most = Math.max(most, count);
        return most;
    }

    static long distinctKeys(int n) {
        Map<Long, Long> last = new HashMap<>();
        long x = 1;
        for (long i = 0; i < n; i++) {
            x = x * 16807 % 2147483647;
            last.put(x, i);
        }
        return last.size();
    }

    static long sort(int n) {
        long[] xs = new long[n];
        long x = 1, sum = 0;
        for (int i = 0; i < n; i++) {
            x = x * 16807 % 2147483647;
            xs[i] = x;
        }
        Arrays.sort(xs);
        for (long y : xs) sum = (sum * 31 + y) % 1000003;
        return sum;
    }

    public static void main(String[] args) {
        int n = Integer.parseInt(args[1]);
        System.out.println(switch (args[0]) {
            case "calls" -> fib(n);
            case "loop" -> longestCollatz(n);
            case "primes" -> countPrimes(n);
            case "distance" -> distance(letters(n, 7), letters(n, 11));
            case "products" -> products(n);
            case "map" -> tally(n);
            case "keys" -> distinctKeys(n);
            case "sort" -> sort(n);
            default -> throw new IllegalArgumentException(args[0]);
        });
    }
}
