#include "mdmath.h"
#include <string.h>

#define PH_OPEN "\xEE\x80\x80"
#define PH_CLOSE "\xEE\x80\x81"
#define MAX_SPAN 20000

static void math_free(gpointer p) {
  OdMdMath *m = p;
  g_free(m->tex);
  g_free(m);
}

static const char *line_end(const char *s) {
  const char *n = strchr(s, '\n');
  return n ? n : s + strlen(s);
}

static gboolean blank_line(const char *s) {
  while (*s == ' ' || *s == '\t' || *s == '>') s++;
  return *s == '\n' || !*s;
}

static const char *find_close(const char *from, const char *close, gboolean dollar) {
  size_t n = strlen(close);
  for (const char *q = from; *q && q - from < MAX_SPAN; q++) {
    if (*q == '\\' && close[0] == '\\' && !strncmp(q, close, n)) return q;
    if (*q == '\\' && q[1]) { if (q[1] == '\n') continue; q++; continue; }
    if (*q == '\n' && blank_line(q + 1)) return NULL;
    if (!strncmp(q, close, n)) return q;
    if (dollar && *q == '$') return NULL;
  }
  return NULL;
}

static int fence_run(const char *s, char *ch) {
  *ch = 0;
  if (*s != '`' && *s != '~') return 0;
  int n = 0;
  while (s[n] == *s) n++;
  if (n < 3) return 0;
  *ch = *s;
  return n;
}

static gboolean list_marker(const char *r) {
  if ((*r == '-' || *r == '*' || *r == '+') && (r[1] == ' ' || r[1] == '\t')) return TRUE;
  int d = 0;
  while (g_ascii_isdigit(r[d]) && d < 9) d++;
  return d && (r[d] == '.' || r[d] == ')') && (r[d + 1] == ' ' || r[d + 1] == '\t' || r[d + 1] == '\n');
}

static const char *const envs[] = {"equation", "equation*", "align", "align*", "gather", "gather*", "multline", "multline*",
                                   "flalign", "flalign*", "alignat", "alignat*", "eqnarray", "eqnarray*", "displaymath", "math", NULL};

static const char *bare_env(const char *s) {
  if (strncmp(s, "\\begin{", 7)) return NULL;
  const char *a = s + 7, *z = strchr(a, '}');
  if (!z || z - a > 20) return NULL;
  char *env = g_strndup(a, z - a);
  const char *r = NULL;
  if (g_strv_contains(envs, env)) {
    char *end = g_strdup_printf("\\end{%s}", env);
    const char *e = strstr(z, end);
    if (e && e - s < MAX_SPAN) r = e + strlen(end);
    g_free(end);
  }
  g_free(env);
  return r;
}

static char *clean_tex(const char *a, const char *z, gboolean quoted) {
  GString *s = g_string_new(NULL);
  for (const char *q = a; q < z; q++) {
    g_string_append_c(s, *q);
    if (*q == '\n' && quoted) {
      while (q + 1 < z && (q[1] == ' ' || q[1] == '\t' || q[1] == '>')) q++;
    }
  }
  return g_string_free(s, FALSE);
}

static void add_math(GString *out, GPtrArray *maths, const char *src, const char *a, const char *z, const char *ta,
                     const char *tz, gboolean display, gboolean quoted) {
  OdMdMath *m = g_new0(OdMdMath, 1);
  m->a = a - src;
  m->z = z - src;
  m->tex = clean_tex(ta, tz, quoted);
  m->display = display;
  g_string_append_printf(out, PH_OPEN "%u" PH_CLOSE, maths->len);
  g_ptr_array_add(maths, m);
}

gsize od_md_front_matter(const char *src) {
  const char *mark = !strncmp(src, "---\n", 4) ? "---" : !strncmp(src, "+++\n", 4) ? "+++" : NULL;
  if (!mark) return 0;
  const char *p = src + 4;
  if (blank_line(p)) return 0;
  for (int lines = 0; *p && lines < 400; lines++) {
    const char *e = line_end(p);
    gsize n = e - p;
    if ((n == 3 && !strncmp(p, mark, 3)) || (mark[0] == '-' && n == 3 && !strncmp(p, "...", 3))) return (*e ? e + 1 : e) - src;
    p = *e ? e + 1 : e;
  }
  return 0;
}

char *od_md_math_prepare(const char *src, GPtrArray **maths_out) {
  *maths_out = NULL;
  if (!strchr(src, '$') && !strstr(src, "\\(") && !strstr(src, "\\[") && !strstr(src, "\\begin{")) return NULL;
  GPtrArray *maths = g_ptr_array_new_with_free_func(math_free);
  GString *out = g_string_sized_new(strlen(src) + 16);
  gsize fm = od_md_front_matter(src);
  g_string_append_len(out, src, fm);
  const char *p = src + fm;
  char fence = 0;
  int fence_len = 0;
  gboolean prev_blank = TRUE, in_list = FALSE, icode = FALSE, quoted = FALSE, line_start = TRUE;
  while (*p) {
    if (line_start) {
      line_start = FALSE;
      const char *le = line_end(p), *q = p;
      int ind = 0;
      while (*q == ' ' || *q == '\t') { ind += *q == '\t' ? 4 : 1; q++; }
      const char *r = q;
      quoted = FALSE;
      while (*r == '>') { quoted = TRUE; r++; while (*r == ' ') r++; }
      char ch;
      int run;
      gboolean raw = FALSE;
      if (fence) {
        run = fence_run(r, &ch);
        if (run >= fence_len && ch == fence && blank_line(r + run)) fence = 0;
        raw = TRUE;
      } else if ((run = fence_run(r, &ch)) && !(ch == '`' && memchr(r + run, '`', le - r - run))) {
        fence = ch;
        fence_len = run;
        raw = TRUE;
      } else if (blank_line(p)) {
        prev_blank = TRUE;
        raw = TRUE;
      } else {
        if (list_marker(r)) in_list = TRUE;
        else if (ind == 0 && prev_blank && !quoted) in_list = FALSE;
        if (icode && ind < 4) icode = FALSE;
        if (ind >= 4 && prev_blank && !in_list && !quoted) icode = TRUE;
        prev_blank = FALSE;
        raw = icode;
        const char *env_end = raw ? NULL : bare_env(r);
        if (env_end) {
          g_string_append_len(out, p, r - p);
          add_math(out, maths, src, r, env_end, r, env_end, TRUE, quoted);
          p = env_end;
          continue;
        }
      }
      if (raw) {
        g_string_append_len(out, p, le - p);
        if (*le) { g_string_append_c(out, '\n'); le++; }
        p = le;
        line_start = TRUE;
        continue;
      }
    }
    char c = *p;
    if (c == '\n') { g_string_append_c(out, c); p++; line_start = TRUE; continue; }
    if (c == '`') {
      int n = 0;
      while (p[n] == '`') n++;
      const char *q = p + n, *found = NULL;
      for (; *q && q - p < MAX_SPAN; q++) {
        if (*q == '\n' && blank_line(q + 1)) break;
        if (*q == '`') {
          int m = 0;
          while (q[m] == '`') m++;
          if (m == n) { found = q; break; }
          q += m - 1;
        }
      }
      const char *to = found ? found + n : p + n;
      g_string_append_len(out, p, to - p);
      p = to;
      continue;
    }
    if (c == '\\') {
      if (p[1] == '(' || p[1] == '[') {
        const char *z = find_close(p + 2, p[1] == '(' ? "\\)" : "\\]", FALSE);
        if (z && z > p + 2) {
          add_math(out, maths, src, p, z + 2, p + 2, z, p[1] == '[', quoted);
          p = z + 2;
          continue;
        }
      }
      g_string_append_c(out, c);
      p++;
      if (*p && *p != '\n') { g_string_append_c(out, *p); p++; }
      continue;
    }
    if (c == '$') {
      if (p[1] == '$') {
        const char *z = find_close(p + 2, "$$", FALSE);
        if (z) {
          const char *a = p + 2;
          while (a < z && g_ascii_isspace(*a)) a++;
          if (a < z) {
            add_math(out, maths, src, p, z + 2, p + 2, z, TRUE, quoted);
            p = z + 2;
            continue;
          }
        }
        g_string_append_len(out, p, 2);
        p += 2;
        continue;
      }
      if (p[1] && !g_ascii_isspace(p[1])) {
        const char *z = find_close(p + 1, "$", TRUE);
        if (z && z > p + 1 && !g_ascii_isspace(z[-1]) && !g_ascii_isdigit(z[1]) && !memchr(p + 1, '`', z - p - 1)) {
          add_math(out, maths, src, p, z + 1, p + 1, z, FALSE, quoted);
          p = z + 1;
          continue;
        }
      }
      g_string_append_c(out, c);
      p++;
      continue;
    }
    if (c == '<' && (g_ascii_isalpha(p[1]) || p[1] == '/' || p[1] == '!')) {
      const char *z = p + 1;
      while (*z && *z != '>' && *z != '\n' && *z != '<') z++;
      if (*z == '>') {
        g_string_append_len(out, p, z + 1 - p);
        p = z + 1;
        continue;
      }
    }
    g_string_append_c(out, c);
    p++;
  }
  if (!maths->len) {
    g_ptr_array_unref(maths);
    g_string_free(out, TRUE);
    return NULL;
  }
  *maths_out = maths;
  return g_string_free(out, FALSE);
}

int od_md_mark_at(const char *s, gsize len, int *bytes, int *kind) {
  if (len < 7 || (memcmp(s, PH_OPEN, 3) && memcmp(s, "\xEE\x80\x82", 3))) return -1;
  *kind = (guchar)s[2] == 0x80 ? 'm' : 'n';
  gsize i = 3;
  int v = 0;
  while (i < len && g_ascii_isdigit(s[i]) && i < 12) v = v * 10 + (s[i++] - '0');
  if (i == 3 || i + 3 > len || memcmp(s + i, PH_CLOSE, 3)) return -1;
  *bytes = i + 3;
  return v;
}

static gboolean fence_line(const char *p, char *fence, int *fence_len) {
  while (*p == ' ' || *p == '>') p++;
  char ch;
  int run = fence_run(p, &ch);
  if (*fence) {
    if (run >= *fence_len && ch == *fence && blank_line(p + run)) *fence = 0;
    return TRUE;
  }
  if (run) { *fence = ch; *fence_len = run; return TRUE; }
  return FALSE;
}

static int note_ref(const char *p) {
  if (p[0] != '[' || p[1] != '^') return 0;
  int n = 2;
  while (p[n] && p[n] != ']' && p[n] != '\n' && p[n] != ' ' && p[n] != '[' && n < 64) n++;
  return p[n] == ']' && n > 2 ? n - 2 : 0;
}

char *od_md_footnotes(const char *src) {
  if (!strstr(src, "[^")) return NULL;
  GHashTable *defs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  GPtrArray *order = g_ptr_array_new_with_free_func(g_free);
  GString *body = g_string_new(NULL);
  char fence = 0;
  int fence_len = 0;
  const char *p = src;
  while (*p) {
    const char *e = line_end(p), *next = *e ? e + 1 : e;
    if (fence_line(p, &fence, &fence_len)) { g_string_append_len(body, p, next - p); p = next; continue; }
    const char *q = p;
    while (*q == ' ' && q - p < 3) q++;
    int n = note_ref(q);
    if (n && q[n + 3] == ':') {
      char *id = g_strndup(q + 2, n);
      GString *text = g_string_new(NULL);
      const char *t = q + n + 4;
      while (*t == ' ') t++;
      g_string_append_len(text, t, e - t);
      p = next;
      gboolean gap = FALSE;
      while (*p) {
        const char *e2 = line_end(p), *n2 = *e2 ? e2 + 1 : e2;
        if (blank_line(p)) { gap = TRUE; p = n2; continue; }
        const char *r = p;
        while (*r == ' ') r++;
        if ((gap && r - p < 4) || note_ref(r) || (r - p < 4 && fence_run(r, &(char){0}))) break;
        g_string_append(text, gap ? "<br>" : " ");
        g_string_append_len(text, r, e2 - r);
        gap = FALSE;
        p = n2;
      }
      if (gap) g_string_append_c(body, '\n');
      if (!g_hash_table_contains(defs, id)) g_hash_table_insert(defs, id, g_string_free(text, FALSE));
      else { g_free(id); g_string_free(text, TRUE); }
      continue;
    }
    g_string_append_len(body, p, next - p);
    p = next;
  }
  if (!g_hash_table_size(defs)) { g_hash_table_unref(defs); g_ptr_array_unref(order); g_string_free(body, TRUE); return NULL; }
  GString *out = g_string_sized_new(body->len + 64);
  fence = 0;
  gboolean line_start = TRUE;
  for (const char *s = body->str; *s;) {
    if (line_start) {
      line_start = FALSE;
      if (fence_line(s, &fence, &fence_len)) {
        const char *e = line_end(s), *next = *e ? e + 1 : e;
        g_string_append_len(out, s, next - s);
        s = next;
        line_start = TRUE;
        continue;
      }
    }
    if (*s == '`') {
      int k = 0;
      while (s[k] == '`') k++;
      const char *z = s + k;
      while (*z && strncmp(z, s, k) && !(*z == '\n' && blank_line(z + 1))) z++;
      const char *to = !strncmp(z, s, k) ? z + k : s + k;
      g_string_append_len(out, s, to - s);
      s = to;
      continue;
    }
    int n = note_ref(s);
    if (n) {
      char *id = g_strndup(s + 2, n);
      if (g_hash_table_contains(defs, id)) {
        guint i;
        for (i = 0; i < order->len && strcmp(order->pdata[i], id); i++) {}
        if (i == order->len) g_ptr_array_add(order, g_strdup(id));
        g_string_append_printf(out, "\xEE\x80\x82%u\xEE\x80\x81", i + 1);
        g_free(id);
        s += n + 3;
        continue;
      }
      g_free(id);
    }
    if (*s == '\n') line_start = TRUE;
    g_string_append_c(out, *s++);
  }
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, defs);
  GPtrArray *rest = g_ptr_array_new();
  while (g_hash_table_iter_next(&it, &k, NULL)) {
    gboolean used = FALSE;
    for (guint i = 0; i < order->len && !used; i++) used = !strcmp(order->pdata[i], k);
    if (!used) g_ptr_array_add(rest, k);
  }
  g_ptr_array_sort(rest, (GCompareFunc)g_strcmp0);
  for (guint i = 0; i < rest->len; i++) g_ptr_array_add(order, g_strdup(rest->pdata[i]));
  g_ptr_array_unref(rest);
  if (out->len && out->str[out->len - 1] != '\n') g_string_append_c(out, '\n');
  g_string_append(out, "\n\xEE\x80\x83\n\n");
  for (guint i = 0; i < order->len; i++) g_string_append_printf(out, "%u. %s\n", i + 1, (char *)g_hash_table_lookup(defs, order->pdata[i]));
  g_hash_table_unref(defs);
  g_ptr_array_unref(order);
  g_string_free(body, TRUE);
  return g_string_free(out, FALSE);
}

const char *od_md_emoji(const char *name, gsize len) {
  static const char *const map[][2] = {
    {"smile", "😄"}, {"smiley", "😃"}, {"grin", "😁"}, {"grinning", "😀"}, {"laughing", "😆"}, {"joy", "😂"}, {"rofl", "🤣"},
    {"wink", "😉"}, {"blush", "😊"}, {"heart_eyes", "😍"}, {"kissing_heart", "😘"}, {"thinking", "🤔"}, {"neutral_face", "😐"},
    {"expressionless", "😑"}, {"roll_eyes", "🙄"}, {"smirk", "😏"}, {"relieved", "😌"}, {"sunglasses", "😎"}, {"sweat_smile", "😅"},
    {"sweat", "😓"}, {"cry", "😢"}, {"sob", "😭"}, {"angry", "😠"}, {"rage", "😡"}, {"scream", "😱"}, {"confused", "😕"},
    {"worried", "😟"}, {"disappointed", "😞"}, {"pensive", "😔"}, {"sleeping", "😴"}, {"zzz", "💤"}, {"mask", "😷"},
    {"nerd_face", "🤓"}, {"upside_down_face", "🙃"}, {"slightly_smiling_face", "🙂"}, {"hugs", "🤗"}, {"shushing_face", "🤫"},
    {"exploding_head", "🤯"}, {"partying_face", "🥳"}, {"star_struck", "🤩"}, {"innocent", "😇"}, {"skull", "💀"},
    {"ghost", "👻"}, {"robot", "🤖"}, {"alien", "👽"}, {"poop", "💩"}, {"hankey", "💩"}, {"clown_face", "🤡"},
    {"+1", "👍"}, {"thumbsup", "👍"}, {"-1", "👎"}, {"thumbsdown", "👎"}, {"ok_hand", "👌"}, {"clap", "👏"}, {"wave", "👋"},
    {"raised_hands", "🙌"}, {"pray", "🙏"}, {"muscle", "💪"}, {"point_right", "👉"}, {"point_left", "👈"}, {"point_up", "☝️"},
    {"point_down", "👇"}, {"v", "✌️"}, {"crossed_fingers", "🤞"}, {"handshake", "🤝"}, {"eyes", "👀"}, {"brain", "🧠"},
    {"heart", "❤️"}, {"broken_heart", "💔"}, {"sparkling_heart", "💖"}, {"blue_heart", "💙"}, {"green_heart", "💚"},
    {"yellow_heart", "💛"}, {"purple_heart", "💜"}, {"black_heart", "🖤"}, {"orange_heart", "🧡"}, {"white_heart", "🤍"},
    {"fire", "🔥"}, {"star", "⭐"}, {"star2", "🌟"}, {"sparkles", "✨"}, {"zap", "⚡"}, {"boom", "💥"}, {"collision", "💥"},
    {"tada", "🎉"}, {"confetti_ball", "🎊"}, {"balloon", "🎈"}, {"gift", "🎁"}, {"trophy", "🏆"}, {"medal_sports", "🏅"},
    {"1st_place_medal", "🥇"}, {"rocket", "🚀"}, {"airplane", "✈️"}, {"car", "🚗"}, {"bike", "🚲"}, {"ship", "🚢"},
    {"house", "🏠"}, {"office", "🏢"}, {"school", "🏫"}, {"hospital", "🏥"}, {"earth_africa", "🌍"}, {"earth_americas", "🌎"},
    {"globe_with_meridians", "🌐"}, {"sunny", "☀️"}, {"cloud", "☁️"}, {"umbrella", "☔"}, {"snowflake", "❄️"}, {"rainbow", "🌈"},
    {"moon", "🌙"}, {"crescent_moon", "🌙"}, {"ocean", "🌊"}, {"seedling", "🌱"}, {"evergreen_tree", "🌲"}, {"deciduous_tree", "🌳"},
    {"palm_tree", "🌴"}, {"cactus", "🌵"}, {"tulip", "🌷"}, {"rose", "🌹"}, {"sunflower", "🌻"}, {"four_leaf_clover", "🍀"},
    {"maple_leaf", "🍁"}, {"fallen_leaf", "🍂"}, {"leaves", "🍃"}, {"apple", "🍎"}, {"green_apple", "🍏"}, {"banana", "🍌"},
    {"pizza", "🍕"}, {"hamburger", "🍔"}, {"coffee", "☕"}, {"tea", "🍵"}, {"beer", "🍺"}, {"wine_glass", "🍷"}, {"cake", "🍰"},
    {"birthday", "🎂"}, {"cat", "🐱"}, {"dog", "🐶"}, {"mouse", "🐭"}, {"rabbit", "🐰"}, {"fox_face", "🦊"}, {"bear", "🐻"},
    {"panda_face", "🐼"}, {"penguin", "🐧"}, {"bird", "🐦"}, {"bug", "🐛"}, {"bee", "🐝"}, {"honeybee", "🐝"}, {"snake", "🐍"},
    {"turtle", "🐢"}, {"fish", "🐟"}, {"whale", "🐳"}, {"octopus", "🐙"}, {"crab", "🦀"}, {"unicorn", "🦄"},
    {"book", "📖"}, {"books", "📚"}, {"notebook", "📓"}, {"memo", "📝"}, {"pencil", "📝"}, {"pencil2", "✏️"}, {"pen", "🖊️"},
    {"page_facing_up", "📄"}, {"page_with_curl", "📃"}, {"bookmark", "🔖"}, {"label", "🏷️"}, {"clipboard", "📋"},
    {"calendar", "📆"}, {"date", "📅"}, {"file_folder", "📁"}, {"open_file_folder", "📂"}, {"card_index", "📇"},
    {"chart_with_upwards_trend", "📈"}, {"chart_with_downwards_trend", "📉"}, {"bar_chart", "📊"}, {"pushpin", "📌"},
    {"round_pushpin", "📍"}, {"paperclip", "📎"}, {"straight_ruler", "📏"}, {"triangular_ruler", "📐"}, {"scissors", "✂️"},
    {"lock", "🔒"}, {"unlock", "🔓"}, {"key", "🔑"}, {"hammer", "🔨"}, {"wrench", "🔧"}, {"gear", "⚙️"}, {"nut_and_bolt", "🔩"},
    {"link", "🔗"}, {"mag", "🔍"}, {"mag_right", "🔎"}, {"bulb", "💡"}, {"flashlight", "🔦"}, {"battery", "🔋"},
    {"electric_plug", "🔌"}, {"computer", "💻"}, {"desktop_computer", "🖥️"}, {"keyboard", "⌨️"}, {"iphone", "📱"},
    {"phone", "☎️"}, {"telephone", "☎️"}, {"email", "📧"}, {"envelope", "✉️"}, {"inbox_tray", "📥"}, {"outbox_tray", "📤"},
    {"package", "📦"}, {"mailbox", "📫"}, {"bell", "🔔"}, {"no_bell", "🔕"}, {"loudspeaker", "📢"}, {"mega", "📣"},
    {"speech_balloon", "💬"}, {"thought_balloon", "💭"}, {"camera", "📷"}, {"movie_camera", "🎥"}, {"tv", "📺"},
    {"musical_note", "🎵"}, {"notes", "🎶"}, {"headphones", "🎧"}, {"microphone", "🎤"}, {"art", "🎨"}, {"video_game", "🎮"},
    {"dart", "🎯"}, {"game_die", "🎲"}, {"soccer", "⚽"}, {"basketball", "🏀"}, {"moneybag", "💰"}, {"dollar", "💵"},
    {"euro", "💶"}, {"credit_card", "💳"}, {"gem", "💎"}, {"hourglass", "⌛"}, {"hourglass_flowing_sand", "⏳"},
    {"alarm_clock", "⏰"}, {"stopwatch", "⏱️"}, {"timer_clock", "⏲️"}, {"watch", "⌚"}, {"warning", "⚠️"}, {"no_entry", "⛔"},
    {"no_entry_sign", "🚫"}, {"x", "❌"}, {"heavy_check_mark", "✔️"}, {"white_check_mark", "✅"}, {"ballot_box_with_check", "☑️"},
    {"heavy_multiplication_x", "✖️"}, {"heavy_plus_sign", "➕"}, {"heavy_minus_sign", "➖"}, {"question", "❓"},
    {"grey_question", "❔"}, {"exclamation", "❗"}, {"grey_exclamation", "❕"}, {"bangbang", "‼️"}, {"100", "💯"},
    {"information_source", "ℹ️"}, {"recycle", "♻️"}, {"arrow_right", "➡️"}, {"arrow_left", "⬅️"}, {"arrow_up", "⬆️"},
    {"arrow_down", "⬇️"}, {"arrows_counterclockwise", "🔄"}, {"repeat", "🔁"}, {"new", "🆕"}, {"free", "🆓"}, {"up", "🆙"},
    {"cool", "🆒"}, {"ok", "🆗"}, {"sos", "🆘"}, {"red_circle", "🔴"}, {"large_blue_circle", "🔵"}, {"green_circle", "🟢"},
    {"yellow_circle", "🟡"}, {"orange_circle", "🟠"}, {"purple_circle", "🟣"}, {"white_circle", "⚪"}, {"black_circle", "⚫"},
    {"red_square", "🟥"}, {"green_square", "🟩"}, {"blue_square", "🟦"}, {"yellow_square", "🟨"}, {"construction", "🚧"},
    {"rotating_light", "🚨"}, {"triangular_flag_on_post", "🚩"}, {"checkered_flag", "🏁"}, {"white_flag", "🏳️"},
    {"flag_kz", "🇰🇿"}, {"kazakhstan", "🇰🇿"}, {"ru", "🇷🇺"}, {"us", "🇺🇸"}, {"gb", "🇬🇧"}, {"de", "🇩🇪"}, {"fr", "🇫🇷"},
    {"es", "🇪🇸"}, {"it", "🇮🇹"}, {"jp", "🇯🇵"}, {"cn", "🇨🇳"}, {"kr", "🇰🇷"}, {"tr", "🇹🇷"}, {"ua", "🇺🇦"}, {"uz", "🇺🇿"},
    {"pl", "🇵🇱"}, {"copyright", "©️"}, {"registered", "®️"}, {"tm", "™️"}, {"bookmark_tabs", "📑"}, {"scroll", "📜"},
    {"newspaper", "📰"}, {"microscope", "🔬"}, {"telescope", "🔭"}, {"test_tube", "🧪"}, {"dna", "🧬"}, {"pill", "💊"},
    {"syringe", "💉"}, {"stethoscope", "🩺"}, {"shield", "🛡️"}, {"crown", "👑"}, {"ring", "💍"}, {"lipstick", "💄"},
    {"tshirt", "👕"}, {"eyeglasses", "👓"}, {"mortar_board", "🎓"}, {"briefcase", "💼"}, {"handbag", "👜"},
    {"man", "👨"}, {"woman", "👩"}, {"boy", "👦"}, {"girl", "👧"}, {"baby", "👶"}, {"family", "👪"}, {"busts_in_silhouette", "👥"},
    {"bust_in_silhouette", "👤"}, {"technologist", "🧑‍💻"}, {"teacher", "🧑‍🏫"}, {"student", "🧑‍🎓"}, {"ninja", "🥷"},
    {"santa", "🎅"}, {"christmas_tree", "🎄"}, {"jack_o_lantern", "🎃"}, {"snowman", "⛄"}, {"fireworks", "🎆"},
    {"sparkler", "🎇"}, {"ribbon", "🎀"}, {"see_no_evil", "🙈"}, {"hear_no_evil", "🙉"}, {"speak_no_evil", "🙊"},
    {"monkey_face", "🐵"}, {"facepalm", "🤦"}, {"shrug", "🤷"}, {"ok_woman", "🙆"}, {"no_good", "🙅"}, {"raising_hand", "🙋"},
    {"zany_face", "🤪"}, {"money_mouth_face", "🤑"}, {"yum", "😋"}, {"stuck_out_tongue", "😛"}, {"stuck_out_tongue_winking_eye", "😜"},
    {"heavy_dollar_sign", "💲"}, {"chart", "💹"}, {"atom_symbol", "⚛️"}, {"infinity", "♾️"}, {"keycap_ten", "🔟"},
    {"one", "1️⃣"}, {"two", "2️⃣"}, {"three", "3️⃣"}, {"four", "4️⃣"}, {"five", "5️⃣"}, {"six", "6️⃣"}, {"seven", "7️⃣"},
    {"eight", "8️⃣"}, {"nine", "9️⃣"}, {"zero", "0️⃣"}, {"hash", "#️⃣"}, {"asterisk", "*️⃣"}, {"arrow_forward", "▶️"},
    {"pause_button", "⏸️"}, {"stop_button", "⏹️"}, {"record_button", "⏺️"}, {"fast_forward", "⏩"}, {"rewind", "⏪"}};
  static GHashTable *h;
  if (!h) {
    h = g_hash_table_new(g_str_hash, g_str_equal);
    for (guint i = 0; i < G_N_ELEMENTS(map); i++) g_hash_table_insert(h, (gpointer)map[i][0], (gpointer)map[i][1]);
  }
  if (len == 0 || len > 40) return NULL;
  char buf[48];
  memcpy(buf, name, len);
  buf[len] = 0;
  return g_hash_table_lookup(h, buf);
}

char *od_md_alerts(const char *src) {
  static const char *const kinds[] = {"NOTE", "TIP", "IMPORTANT", "WARNING", "CAUTION"};
  if (!src || !strstr(src, "[!")) return NULL;
  GString *o = g_string_sized_new(strlen(src) + 16);
  gboolean any = FALSE;
  char fence = 0;
  int fence_n = 0;
  for (const char *r = src; *r;) {
    const char *le = strchr(r, '\n');
    le = le ? le + 1 : r + strlen(r);
    const char *p = r;
    int sp = 0;
    while (*p == ' ' && sp < 4) { p++; sp++; }
    char ch = 0;
    int run = sp < 4 ? fence_run(p, &ch) : 0;
    if (fence) { if (run >= fence_n && ch == fence) fence = 0; }
    else if (run) { fence = ch; fence_n = run; }
    else if (*p == '>') {
      while (*p == '>' || *p == ' ' || *p == '\t') p++;
      for (int k = 0; k < 5; k++) {
        gsize n = strlen(kinds[k]);
        if (strncmp(p, "[!", 2) || g_ascii_strncasecmp(p + 2, kinds[k], n) || p[2 + n] != ']') continue;
        const char *q = p + 3 + n;
        while (*q == ' ' || *q == '\t' || *q == '\r') q++;
        if (*q != '\n' && *q) break;
        g_string_append_len(o, r, p - r);
        g_string_append_printf(o, "\xEE\x80\x84%c", '1' + k);
        g_string_append_len(o, q, le - q);
        any = TRUE;
        r = le;
        goto next;
      }
    }
    g_string_append_len(o, r, le - r);
    r = le;
  next:;
  }
  if (!any) { g_string_free(o, TRUE); return NULL; }
  return g_string_free(o, FALSE);
}
