package dev.jsruntime;

import java.nio.ByteBuffer;
import java.nio.CharBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.Charset;
import java.nio.charset.CharsetDecoder;
import java.nio.charset.CodingErrorAction;
import java.text.Collator;
import java.text.DateFormat;
import java.text.NumberFormat;
import java.text.SimpleDateFormat;
import java.util.Currency;
import java.util.Date;
import java.util.Locale;
import java.util.TimeZone;

/**
 * Internationalisation bridge backed by the platform's CLDR/ICU data via
 * java.text and java.nio.charset. No ICU data is bundled with the runtime.
 */
public final class IntlBridge {
    private static final int NO_STYLE = -1;

    private IntlBridge() {
    }

    private static Locale localeFor(String tag) {
        return tag == null || tag.isEmpty() ? Locale.getDefault() : Locale.forLanguageTag(tag);
    }

    public static String formatNumber(double value, String localeTag, String style,
            int minFractionDigits, int maxFractionDigits, boolean grouping,
            String currencyCode) {
        Locale locale = localeFor(localeTag);
        NumberFormat format;
        if ("currency".equals(style) && currencyCode != null && !currencyCode.isEmpty()) {
            format = NumberFormat.getCurrencyInstance(locale);
            try {
                format.setCurrency(Currency.getInstance(currencyCode));
            } catch (IllegalArgumentException ignored) {
                // keep the locale's default currency
            }
        } else if ("percent".equals(style)) {
            format = NumberFormat.getPercentInstance(locale);
        } else {
            format = NumberFormat.getNumberInstance(locale);
        }
        if (minFractionDigits >= 0) {
            format.setMinimumFractionDigits(minFractionDigits);
        }
        if (maxFractionDigits >= 0) {
            format.setMaximumFractionDigits(maxFractionDigits);
        }
        format.setGroupingUsed(grouping);
        return format.format(value);
    }

    public static String formatDate(double epochMilliseconds, String localeTag,
            String timeZoneId, String dateStyle, String timeStyle, String fields) {
        Locale locale = localeFor(localeTag);
        TimeZone zone = (timeZoneId == null || timeZoneId.isEmpty())
                ? TimeZone.getDefault()
                : TimeZone.getTimeZone(timeZoneId);
        Date date = new Date((long) epochMilliseconds);
        if (fields != null && !fields.isEmpty()) {
            SimpleDateFormat format = new SimpleDateFormat(buildPattern(locale, fields), locale);
            format.setTimeZone(zone);
            return format.format(date);
        }
        int ds = styleFor(dateStyle, DateFormat.MEDIUM);
        int ts = styleFor(timeStyle, NO_STYLE);
        DateFormat format = ts == NO_STYLE
                ? DateFormat.getDateInstance(ds, locale)
                : DateFormat.getDateTimeInstance(ds, ts, locale);
        format.setTimeZone(zone);
        return format.format(date);
    }

    private static int styleFor(String style, int fallback) {
        if (style == null || style.isEmpty()) {
            return fallback;
        }
        switch (style) {
            case "full":
                return DateFormat.FULL;
            case "long":
                return DateFormat.LONG;
            case "medium":
                return DateFormat.MEDIUM;
            case "short":
                return DateFormat.SHORT;
            default:
                return fallback;
        }
    }

    /** Builds a SimpleDateFormat pattern from an Intl.DateTimeFormat options CSV. */
    private static String buildPattern(Locale locale, String fields) {
        String year = "numeric";
        String month = "";
        String day = "";
        String weekday = "";
        String hour = "";
        String minute = "";
        String second = "";
        boolean hour12 = false;
        boolean hasHour12 = false;
        String[] parts = fields.split(",");
        for (String part : parts) {
            int colon = part.indexOf(':');
            String name = colon < 0 ? part : part.substring(0, colon);
            String value = colon < 0 ? "numeric" : part.substring(colon + 1);
            switch (name) {
                case "year":
                    year = value;
                    break;
                case "month":
                    month = value;
                    break;
                case "day":
                    day = value;
                    break;
                case "weekday":
                    weekday = value;
                    break;
                case "hour":
                    hour = value;
                    break;
                case "minute":
                    minute = value;
                    break;
                case "second":
                    second = value;
                    break;
                case "hour12":
                    hour12 = "true".equals(value);
                    hasHour12 = true;
                    break;
                default:
                    break;
            }
        }
        StringBuilder date = new StringBuilder();
        String monthPattern = monthPattern(month);
        String dayPattern = "long".equals(day) || "2-digit".equals(day) ? "dd" : "d";
        String yearPattern = "2-digit".equals(year) ? "yy" : "yyyy";
        boolean usOrder = locale.getLanguage().equals("en")
                && (locale.getCountry().isEmpty() || "US".equals(locale.getCountry()));
        if (usOrder) {
            date.append(monthPattern).append('/').append(dayPattern).append('/').append(yearPattern);
        } else {
            date.append(dayPattern).append('/').append(monthPattern).append('/').append(yearPattern);
        }
        if (!weekday.isEmpty()) {
            date.insert(0, "long".equals(weekday) ? "EEEE, " : "EEE, ");
        }
        StringBuilder time = new StringBuilder();
        if (!hour.isEmpty() || !minute.isEmpty() || !second.isEmpty()) {
            boolean twelveHour = hasHour12 ? hour12 : !locale.getLanguage().equals("en") ? false : false;
            String hourPattern;
            if (twelveHour) {
                hourPattern = "2-digit".equals(hour) ? "hh" : "h";
            } else {
                hourPattern = "2-digit".equals(hour) ? "HH" : "H";
            }
            time.append(hourPattern);
            if (!minute.isEmpty()) {
                time.append(":2-digit".equals(minute) || "numeric".equals(minute) ? ":mm" : ":m");
            }
            if (!second.isEmpty()) {
                time.append("2-digit".equals(second) || "numeric".equals(second) ? ":ss" : ":s");
            }
            if (twelveHour) {
                time.append(" a");
            }
        }
        if (time.length() == 0) {
            return date.toString();
        }
        if (date.length() == 0) {
            return time.toString();
        }
        return date + ", " + time;
    }

    private static String monthPattern(String month) {
        switch (month) {
            case "2-digit":
                return "MM";
            case "long":
                return "MMMM";
            case "short":
                return "MMM";
            case "narrow":
                return "MMMMM";
            case "":
                return "";
            default:
                return "M";
        }
    }

    public static int compare(String left, String right, String localeTag,
            boolean sensitivityBase) {
        Collator collator = Collator.getInstance(localeFor(localeTag));
        if (sensitivityBase) {
            collator.setStrength(Collator.PRIMARY);
        }
        return collator.compare(left, right);
    }

    public static String decode(byte[] data, String charsetName, boolean fatal,
            boolean ignoreBOM) throws CharacterCodingException {
        Charset charset = Charset.forName(charsetName);
        int offset = 0;
        int length = data.length;
        if (!ignoreBOM) {
            if (("UTF-8".equalsIgnoreCase(charset.name()) || "UTF8".equalsIgnoreCase(charset.name()))
                    && length >= 3 && (data[0] & 0xff) == 0xEF
                    && (data[1] & 0xff) == 0xBB && (data[2] & 0xff) == 0xBF) {
                offset = 3;
            } else if ("UTF-16LE".equalsIgnoreCase(charset.name()) && length >= 2
                    && (data[0] & 0xff) == 0xFF && (data[1] & 0xff) == 0xFE) {
                offset = 2;
            } else if ("UTF-16BE".equalsIgnoreCase(charset.name()) && length >= 2
                    && (data[0] & 0xff) == 0xFE && (data[1] & 0xff) == 0xFF) {
                offset = 2;
            }
        }
        ByteBuffer buffer = ByteBuffer.wrap(data, offset, length - offset);
        if (!fatal) {
            return new String(data, offset, length - offset, charset);
        }
        CharsetDecoder decoder = charset.newDecoder()
                .onMalformedInput(CodingErrorAction.REPORT)
                .onUnmappableCharacter(CodingErrorAction.REPORT);
        CharBuffer characters = decoder.decode(buffer);
        return characters.toString();
    }

    public static byte[] encode(String text, String charsetName) {
        return text.getBytes(Charset.forName(charsetName));
    }

    public static byte[] transcode(byte[] data, String fromCharset, String toCharset) {
        String text = new String(data, Charset.forName(fromCharset));
        return text.getBytes(Charset.forName(toCharset));
    }
}
