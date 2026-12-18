#include "mathtex.h"
#include "theme.h"
#include <math.h>
#include <pango/pangocairo.h>
#include <string.h>

#define MAX_SRC 12000
#define MAX_NODES 6000
#define MAX_DEPTH 80
#define MAX_ITEMS 40000
#define MAX_EXTENT 40000.0

#define MATH_FAMILY "DejaVu Math TeX Gyre, Latin Modern Math, STIX Two Math, Noto Sans Math, DejaVu Serif, serif"
#define TEXT_FAMILY "DejaVu Serif, Noto Serif, Liberation Serif, serif"
#define MONO_FAMILY "DejaVu Sans Mono, monospace"

enum { C_ORD, C_OP, C_BIN, C_REL, C_OPEN, C_CLOSE, C_PUNCT, C_INNER, C_NONE };

enum {
  K_SYM, K_LIST, K_FRAC, K_SQRT, K_LEFTRIGHT, K_BIGDELIM, K_ACCENT, K_TEXT, K_SPACE, K_ARRAY, K_STYLE, K_COLOR,
  K_BOX, K_PHANTOM, K_OVERUNDER, K_XARROW, K_CANCEL, K_NOT, K_SMASH
};

enum { F_IT, F_RM, F_BF, F_BI, F_BB, F_CAL, F_FRAK, F_SF, F_TT, F_SCR };

enum { T_RM = 0, T_BOLD = 1, T_ITALIC = 2, T_MONO = 4, T_SANS = 8, T_MATH = 16 };

typedef struct Node Node;
struct Node {
  int kind, cls;
  char *text;
  int face;
  Node *a, *b;
  Node *sup, *sub;
  int limits;
  gboolean deflimits;
  gboolean integral;
  GPtrArray *kids;
  GPtrArray *delims;
  double num;
  int sub_kind;
  char *spec;
  GArray *hlines;
  GArray *rowgap;
  guint32 color;
  gboolean colored;
  gboolean group;
};

typedef struct {
  const char *s, *p, *e;
  int depth, nodes;
  gboolean err, bracket;
  int font;
  GPtrArray *all;
  GPtrArray *strings;
  char *tag;
} Parser;

static void node_free(gpointer d) {
  Node *n = d;
  if (n->kids) g_ptr_array_unref(n->kids);
  if (n->delims) g_ptr_array_unref(n->delims);
  if (n->hlines) g_array_unref(n->hlines);
  if (n->rowgap) g_array_unref(n->rowgap);
  g_free(n->text);
  g_free(n->spec);
  g_free(n);
}

static Node *node(Parser *P, int kind, int cls) {
  if (++P->nodes > MAX_NODES) P->err = TRUE;
  Node *n = g_new0(Node, 1);
  n->kind = kind;
  n->cls = cls;
  n->limits = -1;
  g_ptr_array_add(P->all, n);
  return n;
}

static Node *list_new(Parser *P) {
  Node *n = node(P, K_LIST, C_ORD);
  n->kids = g_ptr_array_new();
  return n;
}

static gunichar letter_in(gunichar c, int font) {
  gboolean up = c >= 'A' && c <= 'Z', low = c >= 'a' && c <= 'z', dig = c >= '0' && c <= '9';
  int i = up ? (int)(c - 'A') : low ? (int)(c - 'a') : 0;
  switch (font) {
  case F_RM: return c;
  case F_IT:
    if (c == 'h') return 0x210E;
    if (up) return 0x1D434 + i;
    if (low) return 0x1D44E + i;
    if (c >= 0x3B1 && c <= 0x3C9) return 0x1D6FC + (c - 0x3B1);
    switch (c) {
    case 0x3F5: return 0x1D716; case 0x3D1: return 0x1D717; case 0x3F0: return 0x1D718;
    case 0x3D5: return 0x1D719; case 0x3F1: return 0x1D71A; case 0x3D6: return 0x1D71B;
    }
    return c;
  case F_BF:
    if (up) return 0x1D400 + i;
    if (low) return 0x1D41A + i;
    if (dig) return 0x1D7CE + (c - '0');
    if (c >= 0x391 && c <= 0x3A9) return 0x1D6A8 + (c - 0x391);
    if (c >= 0x3B1 && c <= 0x3C9) return 0x1D6C2 + (c - 0x3B1);
    return c;
  case F_BI:
    if (up) return 0x1D468 + i;
    if (low) return 0x1D482 + i;
    if (dig) return 0x1D7CE + (c - '0');
    if (c >= 0x391 && c <= 0x3A9) return 0x1D71C + (c - 0x391);
    if (c >= 0x3B1 && c <= 0x3C9) return 0x1D736 + (c - 0x3B1);
    return c;
  case F_BB: {
    static const gunichar ex[26] = {['C' - 'A'] = 0x2102, ['H' - 'A'] = 0x210D, ['N' - 'A'] = 0x2115, ['P' - 'A'] = 0x2119,
                                    ['Q' - 'A'] = 0x211A, ['R' - 'A'] = 0x211D, ['Z' - 'A'] = 0x2124};
    if (up) return ex[i] ? ex[i] : 0x1D538 + i;
    if (low) return 0x1D552 + i;
    if (dig) return 0x1D7D8 + (c - '0');
    return c;
  }
  case F_CAL: case F_SCR: {
    static const gunichar ex[26] = {['B' - 'A'] = 0x212C, ['E' - 'A'] = 0x2130, ['F' - 'A'] = 0x2131, ['H' - 'A'] = 0x210B,
                                    ['I' - 'A'] = 0x2110, ['L' - 'A'] = 0x2112, ['M' - 'A'] = 0x2133, ['R' - 'A'] = 0x211B};
    if (up) return ex[i] ? ex[i] : 0x1D49C + i;
    if (low) return c == 'e' ? 0x212F : c == 'g' ? 0x210A : c == 'o' ? 0x2134 : 0x1D4B6 + i;
    return c;
  }
  case F_FRAK: {
    static const gunichar ex[26] = {['C' - 'A'] = 0x212D, ['H' - 'A'] = 0x210C, ['I' - 'A'] = 0x2111, ['R' - 'A'] = 0x211C, ['Z' - 'A'] = 0x2128};
    if (up) return ex[i] ? ex[i] : 0x1D504 + i;
    if (low) return 0x1D51E + i;
    return c;
  }
  case F_SF:
    if (up) return 0x1D5A0 + i;
    if (low) return 0x1D5BA + i;
    if (dig) return 0x1D7E2 + (c - '0');
    return c;
  case F_TT:
    if (up) return 0x1D670 + i;
    if (low) return 0x1D68A + i;
    if (dig) return 0x1D7F6 + (c - '0');
    return c;
  }
  return c;
}

typedef struct { const char *name, *u; char cls; } Sym;
static const Sym syms[] = {
  {"alpha", "α", 'g'}, {"beta", "β", 'g'}, {"gamma", "γ", 'g'}, {"delta", "δ", 'g'}, {"epsilon", "ϵ", 'g'},
  {"varepsilon", "ε", 'g'}, {"zeta", "ζ", 'g'}, {"eta", "η", 'g'}, {"theta", "θ", 'g'}, {"vartheta", "ϑ", 'g'},
  {"iota", "ι", 'g'}, {"kappa", "κ", 'g'}, {"varkappa", "ϰ", 'g'}, {"lambda", "λ", 'g'}, {"mu", "μ", 'g'},
  {"nu", "ν", 'g'}, {"xi", "ξ", 'g'}, {"omicron", "ο", 'g'}, {"pi", "π", 'g'}, {"varpi", "ϖ", 'g'}, {"rho", "ρ", 'g'},
  {"varrho", "ϱ", 'g'}, {"sigma", "σ", 'g'}, {"varsigma", "ς", 'g'}, {"tau", "τ", 'g'}, {"upsilon", "υ", 'g'},
  {"phi", "ϕ", 'g'}, {"varphi", "φ", 'g'}, {"chi", "χ", 'g'}, {"psi", "ψ", 'g'}, {"omega", "ω", 'g'},
  {"digamma", "ϝ", 'o'},
  {"Gamma", "Γ", 'G'}, {"Delta", "Δ", 'G'}, {"Theta", "Θ", 'G'}, {"Lambda", "Λ", 'G'}, {"Xi", "Ξ", 'G'},
  {"Pi", "Π", 'G'}, {"Sigma", "Σ", 'G'}, {"Upsilon", "Υ", 'G'}, {"Phi", "Φ", 'G'}, {"Psi", "Ψ", 'G'}, {"Omega", "Ω", 'G'},
  {"Alpha", "Α", 'G'}, {"Beta", "Β", 'G'}, {"Epsilon", "Ε", 'G'}, {"Zeta", "Ζ", 'G'}, {"Eta", "Η", 'G'},
  {"Iota", "Ι", 'G'}, {"Kappa", "Κ", 'G'}, {"Mu", "Μ", 'G'}, {"Nu", "Ν", 'G'}, {"Omicron", "Ο", 'G'},
  {"Rho", "Ρ", 'G'}, {"Tau", "Τ", 'G'}, {"Chi", "Χ", 'G'},
  {"varGamma", "𝛤", 'o'}, {"varDelta", "𝛥", 'o'}, {"varTheta", "𝛩", 'o'}, {"varLambda", "𝛬", 'o'},
  {"varXi", "𝛯", 'o'}, {"varPi", "𝛱", 'o'}, {"varSigma", "𝛴", 'o'}, {"varUpsilon", "𝛶", 'o'},
  {"varPhi", "𝛷", 'o'}, {"varPsi", "𝛹", 'o'}, {"varOmega", "𝛺", 'o'},
  {"infty", "∞", 'o'}, {"partial", "𝜕", 'o'}, {"nabla", "∇", 'o'}, {"forall", "∀", 'o'}, {"exists", "∃", 'o'},
  {"nexists", "∄", 'o'}, {"emptyset", "∅", 'o'}, {"varnothing", "⌀", 'o'}, {"aleph", "ℵ", 'o'}, {"beth", "ℶ", 'o'},
  {"hbar", "ℏ", 'o'}, {"hslash", "ℏ", 'o'}, {"ell", "ℓ", 'o'}, {"wp", "℘", 'o'}, {"Re", "ℜ", 'o'}, {"Im", "ℑ", 'o'},
  {"imath", "𝚤", 'o'}, {"jmath", "𝚥", 'o'}, {"angle", "∠", 'o'}, {"measuredangle", "∡", 'o'},
  {"triangle", "△", 'o'}, {"bot", "⊥", 'o'}, {"top", "⊤", 'o'}, {"neg", "¬", 'o'}, {"lnot", "¬", 'o'},
  {"prime", "′", 'o'}, {"backprime", "‵", 'o'}, {"degree", "°", 'o'}, {"surd", "√", 'o'},
  {"flat", "♭", 'o'}, {"natural", "♮", 'o'}, {"sharp", "♯", 'o'}, {"clubsuit", "♣", 'o'}, {"diamondsuit", "♢", 'o'},
  {"heartsuit", "♡", 'o'}, {"spadesuit", "♠", 'o'}, {"checkmark", "✓", 'o'}, {"dagger", "†", 'b'}, {"ddagger", "‡", 'b'},
  {"S", "§", 'o'}, {"P", "¶", 'o'}, {"copyright", "©", 'o'}, {"pounds", "£", 'o'}, {"euro", "€", 'o'},
  {"Box", "□", 'o'}, {"square", "□", 'o'}, {"blacksquare", "■", 'o'}, {"lozenge", "◊", 'o'}, {"blacklozenge", "⧫", 'o'},
  {"bigstar", "★", 'o'}, {"varDelta", "𝛥", 'o'}, {"complement", "∁", 'o'}, {"mho", "℧", 'o'}, {"eth", "ð", 'o'},
  {"diagup", "╱", 'o'}, {"diagdown", "╲", 'o'}, {"Finv", "Ⅎ", 'o'}, {"Game", "⅁", 'o'},
  {"ldots", "…", 'i'}, {"dots", "…", 'i'}, {"dotsc", "…", 'i'}, {"dotso", "…", 'i'}, {"cdots", "⋯", 'i'}, {"dotsb", "⋯", 'i'},
  {"dotsm", "⋯", 'i'}, {"dotsi", "⋯", 'i'}, {"vdots", "⋮", 'o'}, {"ddots", "⋱", 'i'}, {"iddots", "⋰", 'i'},
  {"_", "_", 'o'}, {"%", "%", 'o'}, {"&", "&", 'o'}, {"#", "#", 'o'}, {"$", "$", 'o'}, {"{", "{", '('}, {"}", "}", ')'},
  {"lbrace", "{", '('}, {"rbrace", "}", ')'}, {"|", "‖", 'o'}, {"Vert", "‖", 'o'}, {"vert", "|", 'o'},
  {"lvert", "|", '('}, {"rvert", "|", ')'}, {"lVert", "‖", '('}, {"rVert", "‖", ')'},
  {"langle", "⟨", '('}, {"rangle", "⟩", ')'}, {"lceil", "⌈", '('}, {"rceil", "⌉", ')'}, {"lfloor", "⌊", '('},
  {"rfloor", "⌋", ')'}, {"lbrack", "[", '('}, {"rbrack", "]", ')'}, {"llbracket", "⟦", '('}, {"rrbracket", "⟧", ')'},
  {"lgroup", "⟮", '('}, {"rgroup", "⟯", ')'}, {"ulcorner", "⌜", '('}, {"urcorner", "⌝", ')'},
  {"backslash", "∖", 'o'}, {"slash", "/", 'o'},
  {"sum", "∑", 'O'}, {"prod", "∏", 'O'}, {"coprod", "∐", 'O'}, {"bigcup", "⋃", 'O'}, {"bigcap", "⋂", 'O'},
  {"bigvee", "⋁", 'O'}, {"bigwedge", "⋀", 'O'}, {"bigoplus", "⨁", 'O'}, {"bigotimes", "⨂", 'O'}, {"bigodot", "⨀", 'O'},
  {"biguplus", "⨄", 'O'}, {"bigsqcup", "⨆", 'O'},
  {"int", "∫", 'I'}, {"iint", "∬", 'I'}, {"iiint", "∭", 'I'}, {"iiiint", "⨌", 'I'}, {"oint", "∮", 'I'},
  {"oiint", "∯", 'I'}, {"oiiint", "∰", 'I'}, {"intop", "∫", 'I'}, {"smallint", "∫", 'o'},
  {"pm", "±", 'b'}, {"mp", "∓", 'b'}, {"times", "×", 'b'}, {"div", "÷", 'b'}, {"cdot", "⋅", 'b'}, {"centerdot", "⋅", 'b'},
  {"ast", "∗", 'b'}, {"star", "⋆", 'b'}, {"circ", "∘", 'b'}, {"bullet", "∙", 'b'}, {"cap", "∩", 'b'}, {"cup", "∪", 'b'},
  {"uplus", "⊎", 'b'}, {"sqcap", "⊓", 'b'}, {"sqcup", "⊔", 'b'}, {"vee", "∨", 'b'}, {"lor", "∨", 'b'}, {"wedge", "∧", 'b'},
  {"land", "∧", 'b'}, {"setminus", "∖", 'b'}, {"smallsetminus", "∖", 'b'}, {"wr", "≀", 'b'}, {"diamond", "⋄", 'b'},
  {"bigtriangleup", "△", 'b'}, {"bigtriangledown", "▽", 'b'}, {"triangleleft", "◁", 'b'}, {"triangleright", "▷", 'b'},
  {"oplus", "⊕", 'b'}, {"ominus", "⊖", 'b'}, {"otimes", "⊗", 'b'}, {"oslash", "⊘", 'b'}, {"odot", "⊙", 'b'},
  {"bigcirc", "◯", 'b'}, {"amalg", "⨿", 'b'}, {"ltimes", "⋉", 'b'}, {"rtimes", "⋊", 'b'}, {"dotplus", "∔", 'b'},
  {"boxplus", "⊞", 'b'}, {"boxminus", "⊟", 'b'}, {"boxtimes", "⊠", 'b'}, {"boxdot", "⊡", 'b'}, {"intercal", "⊺", 'b'},
  {"barwedge", "⊼", 'b'}, {"veebar", "⊻", 'b'}, {"curlywedge", "⋏", 'b'}, {"curlyvee", "⋎", 'b'}, {"divideontimes", "⋇", 'b'},
  {"And", "&", 'b'},
  {"leq", "≤", 'r'}, {"le", "≤", 'r'}, {"geq", "≥", 'r'}, {"ge", "≥", 'r'}, {"neq", "≠", 'r'}, {"ne", "≠", 'r'},
  {"leqslant", "⩽", 'r'}, {"geqslant", "⩾", 'r'}, {"leqq", "≦", 'r'}, {"geqq", "≧", 'r'}, {"ll", "≪", 'r'},
  {"gg", "≫", 'r'}, {"lll", "⋘", 'r'}, {"ggg", "⋙", 'r'}, {"lesssim", "≲", 'r'}, {"gtrsim", "≳", 'r'},
  {"lessgtr", "≶", 'r'}, {"gtrless", "≷", 'r'}, {"nless", "≮", 'r'}, {"ngtr", "≯", 'r'}, {"nleq", "≰", 'r'}, {"ngeq", "≱", 'r'},
  {"equiv", "≡", 'r'}, {"not\\equiv", "≢", 'r'}, {"approx", "≈", 'r'}, {"approxeq", "≊", 'r'}, {"sim", "∼", 'r'},
  {"simeq", "≃", 'r'}, {"cong", "≅", 'r'}, {"ncong", "≇", 'r'}, {"nsim", "≁", 'r'}, {"propto", "∝", 'r'},
  {"varpropto", "∝", 'r'}, {"asymp", "≍", 'r'}, {"doteq", "≐", 'r'}, {"triangleq", "≜", 'r'}, {"coloneqq", "≔", 'r'},
  {"eqqcolon", "≕", 'r'}, {"coloneq", "≔", 'r'}, {"Coloneqq", "⩴", 'r'}, {"bumpeq", "≏", 'r'}, {"Bumpeq", "≎", 'r'},
  {"in", "∈", 'r'}, {"notin", "∉", 'r'}, {"ni", "∋", 'r'}, {"owns", "∋", 'r'}, {"subset", "⊂", 'r'}, {"supset", "⊃", 'r'},
  {"subseteq", "⊆", 'r'}, {"supseteq", "⊇", 'r'}, {"subsetneq", "⊊", 'r'}, {"supsetneq", "⊋", 'r'},
  {"nsubseteq", "⊈", 'r'}, {"nsupseteq", "⊉", 'r'}, {"sqsubset", "⊏", 'r'}, {"sqsupset", "⊐", 'r'},
  {"sqsubseteq", "⊑", 'r'}, {"sqsupseteq", "⊒", 'r'}, {"Subset", "⋐", 'r'}, {"Supset", "⋑", 'r'},
  {"prec", "≺", 'r'}, {"succ", "≻", 'r'}, {"preceq", "⪯", 'r'}, {"succeq", "⪰", 'r'}, {"perp", "⊥", 'r'},
  {"parallel", "∥", 'r'}, {"nparallel", "∦", 'r'}, {"mid", "∣", 'r'}, {"nmid", "∤", 'r'}, {"vdash", "⊢", 'r'},
  {"dashv", "⊣", 'r'}, {"models", "⊨", 'r'}, {"vDash", "⊨", 'r'}, {"Vdash", "⊩", 'r'}, {"nvdash", "⊬", 'r'},
  {"smile", "⌣", 'r'}, {"frown", "⌢", 'r'}, {"bowtie", "⋈", 'r'}, {"Join", "⋈", 'r'}, {"therefore", "∴", 'r'},
  {"because", "∵", 'r'}, {"vartriangleleft", "⊲", 'r'}, {"vartriangleright", "⊳", 'r'}, {"trianglelefteq", "⊴", 'r'},
  {"trianglerighteq", "⊵", 'r'}, {"lhd", "⊲", 'b'}, {"rhd", "⊳", 'b'}, {"unlhd", "⊴", 'b'}, {"unrhd", "⊵", 'b'},
  {"eqcirc", "≖", 'r'}, {"circeq", "≗", 'r'}, {"risingdotseq", "≓", 'r'}, {"fallingdotseq", "≒", 'r'},
  {"colon", ":", 'p'}, {"vcentcolon", ":", 'r'}, {"ratio", "∶", 'r'},
  {"to", "→", 'r'}, {"gets", "←", 'r'}, {"rightarrow", "→", 'r'}, {"leftarrow", "←", 'r'}, {"leftrightarrow", "↔", 'r'},
  {"Rightarrow", "⇒", 'r'}, {"Leftarrow", "⇐", 'r'}, {"Leftrightarrow", "⇔", 'r'}, {"implies", "⟹", 'r'},
  {"impliedby", "⟸", 'r'}, {"iff", "⟺", 'r'}, {"longrightarrow", "⟶", 'r'}, {"longleftarrow", "⟵", 'r'},
  {"longleftrightarrow", "⟷", 'r'}, {"Longrightarrow", "⟹", 'r'}, {"Longleftarrow", "⟸", 'r'},
  {"Longleftrightarrow", "⟺", 'r'}, {"mapsto", "↦", 'r'}, {"longmapsto", "⟼", 'r'}, {"hookrightarrow", "↪", 'r'},
  {"hookleftarrow", "↩", 'r'}, {"uparrow", "↑", 'r'}, {"downarrow", "↓", 'r'}, {"updownarrow", "↕", 'r'},
  {"Uparrow", "⇑", 'r'}, {"Downarrow", "⇓", 'r'}, {"Updownarrow", "⇕", 'r'}, {"nearrow", "↗", 'r'},
  {"searrow", "↘", 'r'}, {"swarrow", "↙", 'r'}, {"nwarrow", "↖", 'r'}, {"rightharpoonup", "⇀", 'r'},
  {"rightharpoondown", "⇁", 'r'}, {"leftharpoonup", "↼", 'r'}, {"leftharpoondown", "↽", 'r'},
  {"rightleftharpoons", "⇌", 'r'}, {"leftrightharpoons", "⇋", 'r'}, {"rightleftarrows", "⇄", 'r'},
  {"leftrightarrows", "⇆", 'r'}, {"rightrightarrows", "⇉", 'r'}, {"leftleftarrows", "⇇", 'r'},
  {"twoheadrightarrow", "↠", 'r'}, {"twoheadleftarrow", "↞", 'r'}, {"rightsquigarrow", "⇝", 'r'},
  {"leadsto", "⇝", 'r'}, {"leftrightsquigarrow", "↭", 'r'}, {"curvearrowright", "↷", 'r'}, {"curvearrowleft", "↶", 'r'},
  {"circlearrowright", "↻", 'r'}, {"circlearrowleft", "↺", 'r'}, {"nrightarrow", "↛", 'r'}, {"nleftarrow", "↚", 'r'},
  {"nRightarrow", "⇏", 'r'}, {"nLeftarrow", "⇍", 'r'}, {"nLeftrightarrow", "⇎", 'r'}, {"nleftrightarrow", "↮", 'r'},
  {"Rrightarrow", "⇛", 'r'}, {"Lleftarrow", "⇚", 'r'}, {"upuparrows", "⇈", 'r'}, {"downdownarrows", "⇊", 'r'},
  {"restriction", "↾", 'r'}, {"multimap", "⊸", 'r'},
  {"ldotp", ".", 'p'}, {"cdotp", "⋅", 'p'}, {"lq", "‘", 'o'}, {"rq", "’", 'o'},
  {NULL, NULL, 0}};

static const Sym *sym_find(const char *name) {
  static GHashTable *h;
  if (!h) {
    h = g_hash_table_new(g_str_hash, g_str_equal);
    for (const Sym *s = syms; s->name; s++) if (!g_hash_table_contains(h, s->name)) g_hash_table_insert(h, (gpointer)s->name, (gpointer)s);
  }
  return g_hash_table_lookup(h, name);
}

static int cls_of(char c) {
  switch (c) {
  case 'O': case 'I': return C_OP;
  case 'b': return C_BIN;
  case 'r': return C_REL;
  case '(': return C_OPEN;
  case ')': return C_CLOSE;
  case 'p': return C_PUNCT;
  case 'i': return C_INNER;
  default: return C_ORD;
  }
}

static const struct { const char *name; gboolean limits; } opnames[] = {
  {"sin", 0}, {"cos", 0}, {"tan", 0}, {"cot", 0}, {"sec", 0}, {"csc", 0}, {"arcsin", 0}, {"arccos", 0}, {"arctan", 0},
  {"arccot", 0}, {"sinh", 0}, {"cosh", 0}, {"tanh", 0}, {"coth", 0}, {"sech", 0}, {"csch", 0}, {"exp", 0}, {"log", 0},
  {"ln", 0}, {"lg", 0}, {"dim", 0}, {"ker", 0}, {"hom", 0}, {"deg", 0}, {"arg", 0}, {"tg", 0}, {"ctg", 0}, {"sh", 0},
  {"ch", 0}, {"th", 0}, {"cth", 0}, {"arctg", 0}, {"arcctg", 0}, {"cosec", 0}, {"Ker", 0}, {"rank", 0}, {"tr", 0},
  {"det", 1}, {"gcd", 1}, {"lcm", 1}, {"Pr", 1}, {"sup", 1}, {"inf", 1}, {"max", 1}, {"min", 1}, {"lim", 1},
  {"liminf", 1}, {"limsup", 1}, {"argmax", 1}, {"argmin", 1}, {"injlim", 1}, {"projlim", 1}};

static void skip_space(Parser *P) {
  while (P->p < P->e) {
    if (g_ascii_isspace(*P->p)) P->p++;
    else if (*P->p == '%') { while (P->p < P->e && *P->p != '\n') P->p++; }
    else break;
  }
}

static int peek_cmd(Parser *P, char *buf, int size) {
  if (P->p >= P->e || *P->p != '\\' || P->p + 1 >= P->e) return 0;
  const char *q = P->p + 1;
  if (g_ascii_isalpha(*q)) {
    while (q < P->e && g_ascii_isalpha(*q)) q++;
    if (q < P->e && *q == '*' && q - P->p - 1 < 20) q++;
  } else q = g_utf8_find_next_char(q, P->e) ? g_utf8_find_next_char(q, P->e) : P->e;
  int n = q - P->p - 1;
  if (n >= size) n = size - 1;
  memcpy(buf, P->p + 1, n);
  buf[n] = 0;
  return q - P->p;
}

static gboolean is_cmd(Parser *P, const char *name) {
  char b[40];
  skip_space(P);
  return peek_cmd(P, b, sizeof b) && !strcmp(b, name);
}

static gboolean eat(Parser *P, char c) {
  skip_space(P);
  if (P->p < P->e && *P->p == c) { P->p++; return TRUE; }
  return FALSE;
}

static char *raw_group(Parser *P) {
  skip_space(P);
  if (P->p >= P->e) { P->err = TRUE; return g_strdup(""); }
  if (*P->p != '{') {
    const char *q = g_utf8_find_next_char(P->p, P->e);
    if (!q) q = P->e;
    if (*P->p == '\\') { char b[40]; int n = peek_cmd(P, b, sizeof b); q = P->p + MAX(n, 1); }
    char *r = g_strndup(P->p, q - P->p);
    P->p = q;
    return r;
  }
  int depth = 0;
  const char *a = P->p + 1;
  for (const char *q = P->p; q < P->e; q++) {
    if (*q == '\\' && q + 1 < P->e) { q++; continue; }
    if (*q == '{') depth++;
    else if (*q == '}' && --depth == 0) {
      P->p = q + 1;
      return g_strndup(a, q - a);
    }
  }
  P->err = TRUE;
  P->p = P->e;
  return g_strdup("");
}

static char *raw_opt(Parser *P) {
  skip_space(P);
  if (P->p >= P->e || *P->p != '[') return NULL;
  int depth = 0;
  for (const char *q = P->p + 1; q < P->e; q++) {
    if (*q == '{') depth++;
    else if (*q == '}') depth--;
    else if (*q == ']' && depth <= 0) { char *r = g_strndup(P->p + 1, q - P->p - 1); P->p = q + 1; return r; }
  }
  return NULL;
}

static double dimen(const char *s) {
  char *end;
  double v = g_ascii_strtod(s, &end);
  while (*end == ' ') end++;
  if (end == s) return 0;
  double r = g_str_has_prefix(end, "em") ? v : g_str_has_prefix(end, "ex") ? v * .43 : g_str_has_prefix(end, "mu") ? v / 18
           : g_str_has_prefix(end, "pt") ? v / 10 : g_str_has_prefix(end, "px") ? v / 16 : g_str_has_prefix(end, "cm") ? v * 2.845
           : g_str_has_prefix(end, "mm") ? v * .2845 : g_str_has_prefix(end, "in") ? v * 7.227 : g_str_has_prefix(end, "bp") ? v / 10 : v / 10;
  return CLAMP(r, -40, 40);
}

static gboolean parse_color(const char *s, guint32 *out) {
  static const struct { const char *n; guint32 c; } named[] = {
    {"red", 0xe53935}, {"green", 0x2e9d4f}, {"blue", 0x1e7bff}, {"cyan", 0x00a8c6}, {"magenta", 0xd02fc2}, {"yellow", 0xe0b000},
    {"orange", 0xf08c00}, {"purple", 0x8e44ad}, {"violet", 0x8e44ad}, {"brown", 0x9c6b3c}, {"pink", 0xe75480}, {"teal", 0x00897b},
    {"olive", 0x808000}, {"lime", 0x7cb342}, {"gray", 0x8a8a8a}, {"grey", 0x8a8a8a}, {"darkgray", 0x606060},
    {"lightgray", 0xb0b0b0}, {"navy", 0x2c4ea8}, {"maroon", 0xa03030}, {"gold", 0xd4a017}, {"silver", 0xa8a8a8},
    {"cerulean", 0x1d9bd7}, {"emerald", 0x00a86b}, {"goldenrod", 0xdaa520}, {"salmon", 0xfa8072}, {"plum", 0x8e4585}};
  while (*s == ' ') s++;
  for (guint i = 0; i < G_N_ELEMENTS(named); i++) if (!g_ascii_strcasecmp(s, named[i].n)) { *out = named[i].c; return TRUE; }
  if (!g_ascii_strcasecmp(s, "black") || !g_ascii_strcasecmp(s, "white")) return FALSE;
  const char *h = *s == '#' ? s + 1 : s;
  if (strlen(h) == 6 || strlen(h) == 3) {
    for (const char *q = h; *q; q++) if (!g_ascii_isxdigit(*q)) return FALSE;
    guint32 v = strtoul(h, NULL, 16);
    if (strlen(h) == 3) v = ((v & 0xf00) << 12 | (v & 0xf00) << 8) | ((v & 0xf0) << 8 | (v & 0xf0) << 4) | ((v & 0xf) << 4 | (v & 0xf));
    *out = v;
    return TRUE;
  }
  return FALSE;
}

static Node *parse_expr(Parser *P, gboolean bracket);
static Node *parse_arg(Parser *P);
static Node *parse_nucleus(Parser *P);

static Node *sym_node(Parser *P, gunichar c, int cls, gboolean greek_italic) {
  Node *n = node(P, K_SYM, cls);
  gunichar u = c;
  gboolean latin = (c < 128 && g_ascii_isalpha(c)), digit = c < 128 && g_ascii_isdigit(c);
  gboolean greek_low = (c >= 0x3B1 && c <= 0x3C9) || c == 0x3F5 || c == 0x3D1 || c == 0x3F0 || c == 0x3D5 || c == 0x3F1 || c == 0x3D6;
  gboolean greek_up = c >= 0x391 && c <= 0x3A9;
  if (latin || digit) u = letter_in(c, digit && P->font == F_IT ? F_RM : P->font);
  else if (greek_low && greek_italic) u = letter_in(c, P->font == F_BF || P->font == F_BI ? F_BI : P->font == F_RM ? F_RM : F_IT);
  else if (greek_up && (P->font == F_BF || P->font == F_BI)) u = letter_in(c, P->font);
  char buf[8];
  buf[g_unichar_to_utf8(u, buf)] = 0;
  n->text = g_strdup(buf);
  n->face = T_MATH;
  return n;
}

static Node *text_sym(Parser *P, const char *u, int cls) {
  Node *n = node(P, K_SYM, cls);
  n->text = g_strdup(u);
  n->face = T_MATH;
  return n;
}

static Node *space_node(Parser *P, double em) {
  Node *n = node(P, K_SPACE, C_NONE);
  n->num = em;
  return n;
}

static Node *text_node(Parser *P, const char *raw, int face) {
  GString *s = g_string_new(NULL);
  for (const char *q = raw; *q; q++) {
    if (*q == '\\' && q[1]) {
      q++;
      if (strchr("{}$%&#_ ", *q)) g_string_append_c(s, *q);
      else if (*q == '\\') g_string_append_c(s, ' ');
      else if (g_ascii_isalpha(*q)) {
        const char *a = q;
        while (g_ascii_isalpha(q[1])) q++;
        char *name = g_strndup(a, q - a + 1);
        const Sym *sy = sym_find(name);
        if (sy) g_string_append(s, sy->u);
        else if (!strcmp(name, "quad")) g_string_append(s, " ");
        else if (!strcmp(name, "qquad")) g_string_append(s, "  ");
        g_free(name);
        while (q[1] == ' ') q++;
      }
    } else if (*q == '{' || *q == '}') {
    } else if (*q == '~') g_string_append(s, " ");
    else if (*q == '-' && q[1] == '-' && q[2] == '-') { g_string_append(s, "—"); q += 2; }
    else if (*q == '-' && q[1] == '-') { g_string_append(s, "–"); q++; }
    else if (*q == '\n' || *q == '\t') g_string_append_c(s, ' ');
    else g_string_append_c(s, *q);
  }
  Node *n = node(P, K_TEXT, C_ORD);
  n->text = g_string_free(s, FALSE);
  n->face = face;
  return n;
}

static Node *opname_node(Parser *P, const char *name, gboolean limits) {
  Node *n = node(P, K_TEXT, C_OP);
  n->text = g_strdup(name);
  n->face = T_MATH;
  n->deflimits = limits;
  return n;
}

static char *read_delim(Parser *P) {
  skip_space(P);
  if (P->p >= P->e) { P->err = TRUE; return g_strdup("."); }
  char b[40];
  int n = peek_cmd(P, b, sizeof b);
  if (n) {
    P->p += n;
    if (!strcmp(b, "{") || !strcmp(b, "lbrace")) return g_strdup("{");
    if (!strcmp(b, "}") || !strcmp(b, "rbrace")) return g_strdup("}");
    if (!strcmp(b, "|") || !strcmp(b, "Vert") || !strcmp(b, "lVert") || !strcmp(b, "rVert")) return g_strdup("‖");
    if (!strcmp(b, "vert") || !strcmp(b, "lvert") || !strcmp(b, "rvert") || !strcmp(b, "mid")) return g_strdup("|");
    if (!strcmp(b, "backslash")) return g_strdup("\\");
    const Sym *s = sym_find(b);
    if (s) return g_strdup(s->u);
    P->err = TRUE;
    return g_strdup(".");
  }
  const char *q = g_utf8_find_next_char(P->p, P->e);
  if (!q) q = P->e;
  char *r = g_strndup(P->p, q - P->p);
  P->p = q;
  if (!strcmp(r, "<")) { g_free(r); return g_strdup("⟨"); }
  if (!strcmp(r, ">")) { g_free(r); return g_strdup("⟩"); }
  if (!strchr("()[]|./", *r) && (guchar)*r < 128) P->err = TRUE;
  return r;
}

enum { A_MATRIX, A_ARRAY, A_ALIGN, A_GATHER, A_CASES, A_SUBSTACK };

static Node *parse_array(Parser *P, int kind, const char *spec, int style) {
  Node *n = node(P, K_ARRAY, C_ORD);
  n->sub_kind = kind;
  n->kids = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
  n->hlines = g_array_new(FALSE, FALSE, sizeof(int));
  n->rowgap = g_array_new(FALSE, TRUE, sizeof(double));
  n->spec = g_strdup(spec ? spec : "");
  n->num = style;
  GPtrArray *row = g_ptr_array_new();
  g_ptr_array_add(n->kids, row);
  for (int guard = 0; guard < 100000 && !P->err; guard++) {
    while (is_cmd(P, "hline") || is_cmd(P, "hdashline")) {
      char b[40];
      P->p += peek_cmd(P, b, sizeof b);
      int r = n->kids->len - 1;
      g_array_append_val(n->hlines, r);
    }
    Node *cell = parse_expr(P, FALSE);
    g_ptr_array_add(row, cell);
    skip_space(P);
    if (P->p >= P->e || *P->p == '}') break;
    if (*P->p == '&') { P->p++; continue; }
    if (P->p + 1 < P->e && P->p[0] == '\\' && P->p[1] == '\\') {
      P->p += 2;
      char *gap = raw_opt(P);
      double g = gap ? dimen(gap) : 0;
      g_free(gap);
      g_array_append_val(n->rowgap, g);
      row = g_ptr_array_new();
      g_ptr_array_add(n->kids, row);
      if (n->kids->len > 2000) P->err = TRUE;
      continue;
    }
    break;
  }
  if (n->kids->len > 1) {
    GPtrArray *last = n->kids->pdata[n->kids->len - 1];
    if (last->len == 1 && !((Node *)last->pdata[0])->kids->len) g_ptr_array_remove_index(n->kids, n->kids->len - 1);
  }
  while (n->rowgap->len < n->kids->len) { double z = 0; g_array_append_val(n->rowgap, z); }
  return n;
}

static Node *wrap_delims(Parser *P, Node *body, const char *l, const char *r) {
  Node *n = node(P, K_LEFTRIGHT, C_INNER);
  n->kids = g_ptr_array_new();
  n->delims = g_ptr_array_new_with_free_func(g_free);
  g_ptr_array_add(n->kids, body);
  g_ptr_array_add(n->delims, g_strdup(l));
  g_ptr_array_add(n->delims, g_strdup(r));
  return n;
}

static Node *parse_env(Parser *P) {
  char *name = raw_group(P);
  Node *n = NULL;
  const char *l = NULL, *r = NULL;
  if (!strcmp(name, "matrix") || !strcmp(name, "pmatrix") || !strcmp(name, "bmatrix") || !strcmp(name, "Bmatrix") ||
      !strcmp(name, "vmatrix") || !strcmp(name, "Vmatrix") || !strcmp(name, "smallmatrix") ||
      !strcmp(name, "matrix*") || !strcmp(name, "pmatrix*") || !strcmp(name, "bmatrix*")) {
    char *opt = strchr(name, '*') ? raw_opt(P) : NULL;
    n = parse_array(P, A_MATRIX, opt ? opt : "", !strcmp(name, "smallmatrix") ? 2 : 1);
    g_free(opt);
    switch (name[0]) {
    case 'p': l = "(", r = ")"; break;
    case 'b': l = "[", r = "]"; break;
    case 'B': l = "{", r = "}"; break;
    case 'v': l = "|", r = "|"; break;
    case 'V': l = "‖", r = "‖"; break;
    }
  } else if (!strcmp(name, "array") || !strcmp(name, "subarray")) {
    char *spec = raw_group(P);
    GString *s = g_string_new(NULL);
    for (const char *q = spec; *q; q++) {
      if (strchr("lcr|", *q)) g_string_append_c(s, *q);
      else if (*q == 'p' || *q == 'm' || *q == 'b' || *q == '@' || *q == '>' || *q == '<') {
        if (*q != '@' && *q != '>' && *q != '<') g_string_append_c(s, 'l');
        while (q[1] && q[1] != '{') q++;
        int d = 0;
        for (q++; *q; q++) { if (*q == '{') d++; else if (*q == '}' && --d == 0) break; }
        if (!*q) break;
      }
    }
    n = parse_array(P, A_ARRAY, s->str, !strcmp(name, "subarray") ? 2 : 1);
    g_string_free(s, TRUE);
    g_free(spec);
  } else if (!strcmp(name, "align") || !strcmp(name, "align*") || !strcmp(name, "aligned") || !strcmp(name, "split") ||
             !strcmp(name, "alignat") || !strcmp(name, "alignat*") || !strcmp(name, "alignedat") || !strcmp(name, "flalign") ||
             !strcmp(name, "flalign*") || !strcmp(name, "eqnarray") || !strcmp(name, "eqnarray*")) {
    if (g_str_has_prefix(name, "alignat") || !strcmp(name, "alignedat")) g_free(raw_group(P));
    n = parse_array(P, A_ALIGN, NULL, 0);
  } else if (!strcmp(name, "gather") || !strcmp(name, "gather*") || !strcmp(name, "gathered") || !strcmp(name, "equation") ||
             !strcmp(name, "equation*") || !strcmp(name, "multline") || !strcmp(name, "multline*") || !strcmp(name, "displaymath") ||
             !strcmp(name, "math")) {
    n = parse_array(P, A_GATHER, NULL, 0);
  } else if (!strcmp(name, "cases") || !strcmp(name, "dcases") || !strcmp(name, "rcases") || !strcmp(name, "drcases") ||
             !strcmp(name, "cases*")) {
    n = parse_array(P, A_CASES, "ll", name[0] == 'd' ? 0 : 1);
    if (strstr(name, "rcases")) r = "}"; else l = "{";
  } else {
    P->err = TRUE;
    g_free(name);
    return list_new(P);
  }
  if (!is_cmd(P, "end")) P->err = TRUE;
  else {
    P->p += 4;
    char *end = raw_group(P);
    if (strcmp(end, name)) P->err = TRUE;
    g_free(end);
  }
  g_free(name);
  if (l || r) n = wrap_delims(P, n, l ? l : ".", r ? r : ".");
  return n;
}

static gboolean is_stop(Parser *P) {
  skip_space(P);
  if (P->p >= P->e) return TRUE;
  char c = *P->p;
  if (c == '}' || c == '&') return TRUE;
  if (c == ']' && P->bracket) return TRUE;
  if (c == '\\' && P->p + 1 < P->e) {
    if (P->p[1] == '\\') return TRUE;
    char b[40];
    peek_cmd(P, b, sizeof b);
    if (!strcmp(b, "right") || !strcmp(b, "middle") || !strcmp(b, "end")) return TRUE;
  }
  return FALSE;
}

static void add_prime(Parser *P, Node *atom, int count) {
  if (!atom->sup) atom->sup = list_new(P);
  Node *s = atom->sup->kind == K_LIST ? atom->sup : NULL;
  if (!s) { s = list_new(P); g_ptr_array_add(s->kids, atom->sup); atom->sup = s; }
  const char *p = count == 1 ? "′" : count == 2 ? "″" : count == 3 ? "‴" : "⁗";
  g_ptr_array_insert(s->kids, 0, text_sym(P, p, C_ORD));
}

static Node *parse_atom(Parser *P) {
  Node *n = parse_nucleus(P);
  if (!n) return NULL;
  for (int guard = 0; guard < 64; guard++) {
    skip_space(P);
    if (P->p >= P->e) break;
    if (*P->p == '^' || *P->p == '_') {
      gboolean up = *P->p == '^';
      P->p++;
      Node *arg = parse_arg(P);
      if (!arg) { P->err = TRUE; break; }
      Node **slot = up ? &n->sup : &n->sub;
      if (*slot && (*slot)->kind == K_LIST && !(*slot)->group) g_ptr_array_add((*slot)->kids, arg);
      else if (*slot) { Node *l = list_new(P); g_ptr_array_add(l->kids, *slot); g_ptr_array_add(l->kids, arg); *slot = l; }
      else *slot = arg;
    } else if (*P->p == '\'') {
      int c = 0;
      while (P->p < P->e && *P->p == '\'') { P->p++; c++; }
      if (n->sup || n->sub) add_prime(P, n, MIN(c, 4));
      else {
        Node *l = list_new(P);
        l->group = TRUE;
        g_ptr_array_add(l->kids, n);
        g_ptr_array_add(l->kids, text_sym(P, c == 1 ? "′" : c == 2 ? "″" : c == 3 ? "‴" : "⁗", C_ORD));
        n = l;
      }
    } else if (is_cmd(P, "limits")) { P->p += 7; n->limits = 1; }
    else if (is_cmd(P, "nolimits")) { P->p += 9; n->limits = 0; }
    else if (is_cmd(P, "displaylimits")) { P->p += 14; n->limits = -1; }
    else break;
  }
  return n;
}

static Node *parse_group(Parser *P) {
  gboolean br = P->bracket;
  P->bracket = FALSE;
  Node *l = parse_expr(P, FALSE);
  P->bracket = br;
  if (!eat(P, '}')) P->err = TRUE;
  l->group = TRUE;
  return l;
}

static Node *parse_arg(Parser *P) {
  skip_space(P);
  if (P->p >= P->e) { P->err = TRUE; return NULL; }
  if (*P->p == '{') { P->p++; return parse_group(P); }
  if (*P->p == '}' || *P->p == '&' || *P->p == '^' || *P->p == '_') { P->err = TRUE; return NULL; }
  return parse_nucleus(P);
}

static Node *font_arg(Parser *P, int font) {
  int was = P->font;
  P->font = font;
  Node *n = parse_arg(P);
  P->font = was;
  return n;
}

static Node *frac_node(Parser *P, Node *a, Node *b, gboolean rule, int style) {
  Node *f = node(P, K_FRAC, C_INNER);
  f->a = a ? a : list_new(P);
  f->b = b ? b : list_new(P);
  f->num = rule;
  f->sub_kind = style;
  return f;
}

static Node *parse_command(Parser *P, const char *c) {
  const Sym *s = sym_find(c);
  if (s) {
    if (s->cls == 'g') {
      gunichar u = g_utf8_get_char(s->u);
      return sym_node(P, u, C_ORD, TRUE);
    }
    if (s->cls == 'G') return sym_node(P, g_utf8_get_char(s->u), C_ORD, FALSE);
    Node *n = text_sym(P, s->u, cls_of(s->cls));
    if (s->cls == 'O') n->deflimits = TRUE;
    if (s->cls == 'I') n->integral = TRUE;
    if (s->cls == 'O' || s->cls == 'I') n->sub_kind = 1;
    return n;
  }
  for (guint i = 0; i < G_N_ELEMENTS(opnames); i++)
    if (!strcmp(c, opnames[i].name)) return opname_node(P, c, opnames[i].limits);
  static const struct { const char *n; int f; } fonts[] = {
    {"mathbf", F_BF}, {"mathrm", F_RM}, {"mathit", F_IT}, {"mathbb", F_BB}, {"mathcal", F_CAL}, {"mathscr", F_SCR},
    {"mathfrak", F_FRAK}, {"mathsf", F_SF}, {"mathtt", F_TT}, {"boldsymbol", F_BI}, {"bm", F_BI}, {"mathbold", F_BF},
    {"Bbb", F_BB}, {"bold", F_BF}, {"mathnormal", F_IT}, {"pmb", F_BI}, {"symbf", F_BF}, {"symrm", F_RM}, {"symit", F_IT}};
  for (guint i = 0; i < G_N_ELEMENTS(fonts); i++)
    if (!strcmp(c, fonts[i].n)) {
      Node *a = font_arg(P, fonts[i].f);
      if (a && a->kind == K_LIST) a->group = TRUE;
      return a;
    }
  static const struct { const char *n; int face; } texts[] = {
    {"text", T_RM}, {"textrm", T_RM}, {"mbox", T_RM}, {"hbox", T_RM}, {"textnormal", T_RM}, {"textup", T_RM},
    {"textbf", T_BOLD}, {"textit", T_ITALIC}, {"textsl", T_ITALIC}, {"emph", T_ITALIC}, {"texttt", T_MONO},
    {"textsf", T_SANS}, {"textmd", T_RM}};
  for (guint i = 0; i < G_N_ELEMENTS(texts); i++)
    if (!strcmp(c, texts[i].n)) { char *raw = raw_group(P); Node *n = text_node(P, raw, texts[i].face); g_free(raw); return n; }
  static const struct { const char *n; double em; } spaces[] = {
    {",", 3 / 18.}, {"thinspace", 3 / 18.}, {":", 4 / 18.}, {">", 4 / 18.}, {"medspace", 4 / 18.}, {";", 5 / 18.},
    {"thickspace", 5 / 18.}, {"!", -3 / 18.}, {"negthinspace", -3 / 18.}, {"negmedspace", -4 / 18.},
    {"negthickspace", -5 / 18.}, {"quad", 1}, {"qquad", 2}, {" ", .28}, {"enspace", .5}, {"space", .28},
    {"nobreakspace", .28}, {"enskip", .5}};
  for (guint i = 0; i < G_N_ELEMENTS(spaces); i++) if (!strcmp(c, spaces[i].n)) return space_node(P, spaces[i].em);
  if (!strcmp(c, "hspace") || !strcmp(c, "hspace*") || !strcmp(c, "kern") || !strcmp(c, "mkern") || !strcmp(c, "hskip") ||
      !strcmp(c, "mskip") || !strcmp(c, "mspace")) {
    char *d;
    skip_space(P);
    if (P->p < P->e && *P->p == '{') d = raw_group(P);
    else {
      const char *a = P->p;
      while (P->p < P->e && (g_ascii_isdigit(*P->p) || *P->p == '.' || *P->p == '-')) P->p++;
      while (P->p < P->e && g_ascii_isalpha(*P->p) && P->p - a < 12) P->p++;
      d = g_strndup(a, P->p - a);
    }
    Node *n = space_node(P, dimen(d));
    g_free(d);
    return n;
  }
  if (!strcmp(c, "frac") || !strcmp(c, "dfrac") || !strcmp(c, "tfrac") || !strcmp(c, "cfrac")) {
    Node *a = parse_arg(P), *b = a ? parse_arg(P) : NULL;
    return frac_node(P, a, b, TRUE, c[0] == 'd' || c[0] == 'c' ? 0 : c[0] == 't' ? 1 : -1);
  }
  if (!strcmp(c, "binom") || !strcmp(c, "dbinom") || !strcmp(c, "tbinom")) {
    Node *a = parse_arg(P), *b = a ? parse_arg(P) : NULL;
    Node *f = frac_node(P, a, b, FALSE, c[0] == 'd' ? 0 : c[0] == 't' ? 1 : -1);
    Node *w = wrap_delims(P, f, "(", ")");
    w->sub_kind = 1;
    return w;
  }
  if (!strcmp(c, "sqrt")) {
    Node *n = node(P, K_SQRT, C_ORD);
    skip_space(P);
    if (P->p < P->e && *P->p == '[') {
      P->p++;
      gboolean br = P->bracket;
      P->bracket = TRUE;
      n->b = parse_expr(P, TRUE);
      P->bracket = br;
      if (!eat(P, ']')) P->err = TRUE;
    }
    n->a = parse_arg(P);
    if (!n->a) n->a = list_new(P);
    return n;
  }
  if (!strcmp(c, "left")) {
    Node *n = node(P, K_LEFTRIGHT, C_INNER);
    n->kids = g_ptr_array_new();
    n->delims = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(n->delims, read_delim(P));
    for (int guard = 0; guard < 200; guard++) {
      g_ptr_array_add(n->kids, parse_expr(P, FALSE));
      if (is_cmd(P, "middle")) { P->p += 7; g_ptr_array_add(n->delims, read_delim(P)); continue; }
      if (is_cmd(P, "right")) { P->p += 6; g_ptr_array_add(n->delims, read_delim(P)); return n; }
      break;
    }
    P->err = TRUE;
    return n;
  }
  if (!strcmp(c, "right") || !strcmp(c, "middle")) { P->err = TRUE; return NULL; }
  static const struct { const char *n; double size; int cls; } bigs[] = {
    {"big", 1.2, C_ORD}, {"Big", 1.8, C_ORD}, {"bigg", 2.4, C_ORD}, {"Bigg", 3.0, C_ORD},
    {"bigl", 1.2, C_OPEN}, {"Bigl", 1.8, C_OPEN}, {"biggl", 2.4, C_OPEN}, {"Biggl", 3.0, C_OPEN},
    {"bigr", 1.2, C_CLOSE}, {"Bigr", 1.8, C_CLOSE}, {"biggr", 2.4, C_CLOSE}, {"Biggr", 3.0, C_CLOSE},
    {"bigm", 1.2, C_REL}, {"Bigm", 1.8, C_REL}, {"biggm", 2.4, C_REL}, {"Biggm", 3.0, C_REL}};
  for (guint i = 0; i < G_N_ELEMENTS(bigs); i++)
    if (!strcmp(c, bigs[i].n)) {
      Node *n = node(P, K_BIGDELIM, bigs[i].cls);
      n->text = read_delim(P);
      n->num = bigs[i].size;
      return n;
    }
  static const struct { const char *n, *glyph; int kind; } accents[] = {
    {"hat", "ˆ", 0}, {"check", "ˇ", 0}, {"tilde", "˜", 0}, {"acute", "ˊ", 0}, {"grave", "ˋ", 0}, {"dot", "˙", 0},
    {"ddot", "¨", 0}, {"breve", "˘", 0}, {"mathring", "˚", 0}, {"vec", "→", 1}, {"bar", NULL, 2},
    {"overline", NULL, 3}, {"underline", NULL, 4}, {"widehat", NULL, 5}, {"widetilde", NULL, 6},
    {"overrightarrow", NULL, 7}, {"overleftarrow", NULL, 8}, {"overleftrightarrow", NULL, 9},
    {"overbrace", NULL, 10}, {"underbrace", NULL, 11}, {"utilde", NULL, 12}, {"underrightarrow", NULL, 13},
    {"underleftarrow", NULL, 14}, {"wideparen", NULL, 15}, {"overparen", NULL, 15}, {"widecheck", NULL, 16},
    {"dddot", "⋯", 0}, {"Vec", "→", 1}, {"hat*", "ˆ", 0}};
  for (guint i = 0; i < G_N_ELEMENTS(accents); i++)
    if (!strcmp(c, accents[i].n)) {
      Node *n = node(P, K_ACCENT, accents[i].kind == 10 || accents[i].kind == 11 ? C_OP : C_ORD);
      n->text = accents[i].glyph ? g_strdup(accents[i].glyph) : NULL;
      n->sub_kind = accents[i].kind;
      n->a = parse_arg(P);
      if (!n->a) n->a = list_new(P);
      if (accents[i].kind == 10 || accents[i].kind == 11) { n->deflimits = TRUE; n->limits = 1; }
      return n;
    }
  if (!strcmp(c, "operatorname") || !strcmp(c, "operatorname*") || !strcmp(c, "mathop") || !strcmp(c, "DeclareMathOperator")) {
    if (!strcmp(c, "mathop")) {
      Node *a = parse_arg(P);
      if (a) { a->cls = C_OP; a->group = FALSE; a->deflimits = TRUE; }
      return a;
    }
    char *raw = raw_group(P);
    Node *n = text_node(P, raw, T_MATH);
    n->cls = C_OP;
    n->deflimits = strchr(c, '*') != NULL;
    g_free(raw);
    return n;
  }
  static const struct { const char *n; int cls; } classes[] = {
    {"mathrel", C_REL}, {"mathbin", C_BIN}, {"mathord", C_ORD}, {"mathopen", C_OPEN}, {"mathclose", C_CLOSE},
    {"mathpunct", C_PUNCT}, {"mathinner", C_INNER}};
  for (guint i = 0; i < G_N_ELEMENTS(classes); i++)
    if (!strcmp(c, classes[i].n)) {
      Node *a = parse_arg(P);
      if (a) { a->cls = classes[i].cls; a->group = FALSE; }
      return a;
    }
  if (!strcmp(c, "displaystyle") || !strcmp(c, "textstyle") || !strcmp(c, "scriptstyle") || !strcmp(c, "scriptscriptstyle")) {
    Node *n = node(P, K_STYLE, C_NONE);
    n->num = c[0] == 'd' ? 0 : c[0] == 't' ? 1 : !strcmp(c, "scriptstyle") ? 2 : 3;
    return n;
  }
  if (!strcmp(c, "color")) {
    char *raw = raw_group(P);
    Node *n = node(P, K_COLOR, C_NONE);
    n->colored = parse_color(raw, &n->color);
    g_free(raw);
    return n;
  }
  if (!strcmp(c, "textcolor") || !strcmp(c, "colorbox")) {
    char *raw = raw_group(P);
    Node *a = parse_arg(P);
    guint32 col;
    if (a && c[0] == 't' && parse_color(raw, &col)) {
      Node *l = list_new(P);
      g_ptr_array_add(l->kids, a);
      l->group = TRUE;
      l->colored = TRUE;
      l->color = col;
      a = l;
    }
    g_free(raw);
    return a;
  }
  if (!strcmp(c, "boxed") || !strcmp(c, "fbox") || !strcmp(c, "framebox")) {
    Node *n = node(P, K_BOX, C_ORD);
    if (c[0] == 'f') { char *raw = raw_group(P); n->a = text_node(P, raw, T_RM); g_free(raw); }
    else n->a = parse_arg(P);
    if (!n->a) n->a = list_new(P);
    return n;
  }
  if (!strcmp(c, "phantom") || !strcmp(c, "hphantom") || !strcmp(c, "vphantom")) {
    Node *n = node(P, K_PHANTOM, C_ORD);
    n->sub_kind = c[0] == 'h' ? 1 : c[0] == 'v' ? 2 : 0;
    n->a = parse_arg(P);
    if (!n->a) n->a = list_new(P);
    return n;
  }
  if (!strcmp(c, "smash")) {
    raw_opt(P);
    Node *n = node(P, K_SMASH, C_ORD);
    n->a = parse_arg(P);
    if (!n->a) n->a = list_new(P);
    return n;
  }
  if (!strcmp(c, "mathstrut") || !strcmp(c, "strut")) {
    Node *n = node(P, K_PHANTOM, C_ORD);
    n->sub_kind = 2;
    n->a = text_sym(P, "(", C_ORD);
    return n;
  }
  if (!strcmp(c, "stackrel") || !strcmp(c, "overset") || !strcmp(c, "underset") || !strcmp(c, "underaccent") || !strcmp(c, "overaccent")) {
    Node *n = node(P, K_OVERUNDER, C_ORD);
    Node *s = parse_arg(P), *b = s ? parse_arg(P) : NULL;
    n->a = b ? b : list_new(P);
    if (c[0] == 'u') n->sub = s; else n->sup = s;
    n->cls = c[0] == 's' ? C_REL : (n->a->kind == K_SYM ? n->a->cls : C_ORD);
    return n;
  }
  if (!strcmp(c, "xrightarrow") || !strcmp(c, "xleftarrow") || !strcmp(c, "xLeftarrow") || !strcmp(c, "xRightarrow") ||
      !strcmp(c, "xleftrightarrow") || !strcmp(c, "xmapsto")) {
    Node *n = node(P, K_XARROW, C_REL);
    skip_space(P);
    if (P->p < P->e && *P->p == '[') {
      P->p++;
      gboolean br = P->bracket;
      P->bracket = TRUE;
      n->sub = parse_expr(P, TRUE);
      P->bracket = br;
      if (!eat(P, ']')) P->err = TRUE;
    }
    n->sup = parse_arg(P);
    n->sub_kind = !strcmp(c, "xleftarrow") ? 1 : !strcmp(c, "xLeftarrow") ? 3 : !strcmp(c, "xRightarrow") ? 2
                : !strcmp(c, "xleftrightarrow") ? 4 : 0;
    return n;
  }
  if (!strcmp(c, "cancel") || !strcmp(c, "bcancel") || !strcmp(c, "xcancel") || !strcmp(c, "sout")) {
    Node *n = node(P, K_CANCEL, C_ORD);
    n->sub_kind = c[0] == 'b' ? 1 : c[0] == 'x' ? 2 : c[0] == 's' ? 3 : 0;
    n->a = parse_arg(P);
    if (!n->a) n->a = list_new(P);
    return n;
  }
  if (!strcmp(c, "not")) {
    Node *a = parse_nucleus(P);
    if (!a) return NULL;
    if (a->kind == K_SYM) {
      static const char *pairs[][2] = {{"=", "≠"}, {"∈", "∉"}, {"⊂", "⊄"}, {"⊃", "⊅"}, {"⊆", "⊈"}, {"⊇", "⊉"}, {"≡", "≢"},
                                       {"<", "≮"}, {">", "≯"}, {"≤", "≰"}, {"≥", "≱"}, {"∼", "≁"}, {"≅", "≇"}, {"≈", "≉"},
                                       {"∣", "∤"}, {"∥", "∦"}, {"∋", "∌"}, {"→", "↛"}, {"←", "↚"}, {"⇒", "⇏"}};
      for (guint i = 0; i < G_N_ELEMENTS(pairs); i++)
        if (!strcmp(a->text, pairs[i][0])) { g_free(a->text); a->text = g_strdup(pairs[i][1]); return a; }
    }
    Node *n = node(P, K_NOT, a->cls);
    n->a = a;
    return n;
  }
  if (!strcmp(c, "pmod") || !strcmp(c, "bmod") || !strcmp(c, "mod") || !strcmp(c, "pod")) {
    Node *l = list_new(P);
    l->group = TRUE;
    if (!strcmp(c, "bmod")) { Node *m = opname_node(P, "mod", FALSE); m->cls = C_BIN; g_ptr_array_add(l->kids, m); return l; }
    Node *a = parse_arg(P);
    g_ptr_array_add(l->kids, space_node(P, c[0] == 'p' ? 1 : .6));
    if (c[1] != 'm' || c[0] == 'p') g_ptr_array_add(l->kids, text_sym(P, "(", C_OPEN));
    if (strcmp(c, "pod")) {
      g_ptr_array_add(l->kids, opname_node(P, "mod", FALSE));
      g_ptr_array_add(l->kids, space_node(P, 6 / 18.));
      ((Node *)l->kids->pdata[l->kids->len - 2])->cls = C_ORD;
    }
    if (a) g_ptr_array_add(l->kids, a);
    if (c[1] != 'm' || c[0] == 'p') g_ptr_array_add(l->kids, text_sym(P, ")", C_CLOSE));
    return l;
  }
  if (!strcmp(c, "begin")) return parse_env(P);
  if (!strcmp(c, "substack")) {
    if (!eat(P, '{')) { P->err = TRUE; return NULL; }
    Node *a = parse_array(P, A_SUBSTACK, "c", 2);
    if (!eat(P, '}')) P->err = TRUE;
    return a;
  }
  if (!strcmp(c, "tag") || !strcmp(c, "tag*")) {
    char *raw = raw_group(P);
    if (!P->tag) P->tag = g_strdup_printf(c[3] ? "%s" : "(%s)", raw);
    g_free(raw);
    return list_new(P);
  }
  if (!strcmp(c, "label") || !strcmp(c, "ref") || !strcmp(c, "eqref")) {
    char *raw = raw_group(P);
    Node *n = c[0] == 'l' ? list_new(P) : text_node(P, raw, T_RM);
    g_free(raw);
    return n;
  }
  static const char *ignored[] = {"nonumber", "notag", "relax", "nobreak", "allowbreak", "protect", "hfill", "hline",
                                  "hdashline", "limits", "nolimits", "displaylimits", "noindent", "centering", "small",
                                  "normalsize", "large", "Large", "scriptsize", "footnotesize", "tiny", "huge", "Huge",
                                  "newline", "cr", NULL};
  if (g_strv_contains(ignored, c)) return list_new(P);
  if (!strcmp(c, "over") || !strcmp(c, "choose") || !strcmp(c, "atop")) return NULL;
  if (!strcmp(c, "lim") || !strcmp(c, "varlimsup") || !strcmp(c, "varliminf")) return opname_node(P, "lim", TRUE);
  if (!strcmp(c, "unicode")) { char *raw = raw_group(P); gunichar u = strtoul(raw, NULL, raw[0] == 'x' || (raw[0] == '0' && raw[1] == 'x') ? 16 : 10); g_free(raw);
    char b[8] = {0}; if (g_unichar_validate(u) && u) g_unichar_to_utf8(u, b); return text_sym(P, b, C_ORD); }
  P->err = TRUE;
  return NULL;
}

static Node *parse_nucleus(Parser *P) {
  if (P->err) return NULL;
  if (++P->depth > MAX_DEPTH) { P->err = TRUE; P->depth--; return NULL; }
  Node *n = NULL;
  skip_space(P);
  if (is_stop(P)) { P->depth--; return NULL; }
  char c = *P->p;
  if (c == '{') { P->p++; n = parse_group(P); }
  else if (c == '^' || c == '_') n = list_new(P);
  else if (c == '\\') {
    char b[40];
    int len = peek_cmd(P, b, sizeof b);
    P->p += MAX(len, 1);
    n = parse_command(P, b);
    if (!n && !P->err) n = list_new(P);
  } else if (c == '~') { P->p++; n = space_node(P, .28); }
  else if (c == '\'') n = list_new(P);
  else {
    gunichar u = g_utf8_get_char_validated(P->p, P->e - P->p);
    if (u == (gunichar)-1 || u == (gunichar)-2) { P->err = TRUE; P->depth--; return NULL; }
    P->p = g_utf8_next_char(P->p);
    switch (u) {
    case '+': n = text_sym(P, "+", C_BIN); break;
    case '-': case 0x2212: n = text_sym(P, "−", C_BIN); break;
    case '*': n = text_sym(P, "∗", C_BIN); break;
    case '=': n = text_sym(P, "=", C_REL); break;
    case '<': n = text_sym(P, "<", C_REL); break;
    case '>': n = text_sym(P, ">", C_REL); break;
    case ':': n = text_sym(P, ":", C_REL); break;
    case ',': n = text_sym(P, ",", C_PUNCT); break;
    case ';': n = text_sym(P, ";", C_PUNCT); break;
    case '(': case '[': n = text_sym(P, u == '(' ? "(" : "[", C_OPEN); break;
    case ')': case ']': n = text_sym(P, u == ')' ? ")" : "]", C_CLOSE); break;
    case '!': case '?': n = text_sym(P, u == '!' ? "!" : "?", C_CLOSE); break;
    case '|': n = text_sym(P, "|", C_ORD); break;
    case '#': case '$': n = list_new(P); break;
    default: {
      gboolean bin = u == 0xB1 || u == 0xD7 || u == 0xF7 || u == 0x2213 || u == 0x22C5 || u == 0x2219 || u == 0x2218;
      gboolean rel = u == 0x2264 || u == 0x2265 || u == 0x2260 || u == 0x2248 || u == 0x2261 || u == 0x2208 || u == 0x2192 ||
                     u == 0x21D2 || u == 0x21D4 || u == 0x2282 || u == 0x2286 || u == 0x221D || u == 0x223C;
      gboolean op = u == 0x2211 || u == 0x220F || u == 0x222B;
      n = sym_node(P, u, bin ? C_BIN : rel ? C_REL : op ? C_OP : C_ORD, TRUE);
      if (op) { n->sub_kind = 1; n->deflimits = u != 0x222B; n->integral = u == 0x222B; }
    }
    }
  }
  P->depth--;
  return n;
}

static Node *parse_expr(Parser *P, gboolean bracket) {
  if (++P->depth > MAX_DEPTH) { P->err = TRUE; P->depth--; return list_new(P); }
  gboolean br = P->bracket;
  P->bracket = bracket;
  Node *l = list_new(P), *num = NULL;
  int over = 0;
  while (!P->err && !is_stop(P)) {
    if (is_cmd(P, "over") || is_cmd(P, "choose") || is_cmd(P, "atop")) {
      char b[40];
      P->p += peek_cmd(P, b, sizeof b);
      over = b[0] == 'o' ? 1 : b[0] == 'c' ? 2 : 3;
      num = l;
      l = list_new(P);
      continue;
    }
    Node *a = parse_atom(P);
    if (!a) { if (!P->err && !is_stop(P)) P->err = TRUE; break; }
    g_ptr_array_add(l->kids, a);
  }
  if (num) {
    Node *f = frac_node(P, num, l, over == 1, -1);
    l = list_new(P);
    g_ptr_array_add(l->kids, over == 2 ? wrap_delims(P, f, "(", ")") : f);
    if (over == 2) ((Node *)l->kids->pdata[0])->sub_kind = 1;
  }
  P->bracket = br;
  P->depth--;
  return l;
}

static Node *parse_root(Parser *P) {
  Node *a = parse_array(P, A_ALIGN, NULL, -1);
  skip_space(P);
  if (P->p < P->e) P->err = TRUE;
  GPtrArray *rows = a->kids;
  if (rows->len == 1 && ((GPtrArray *)rows->pdata[0])->len == 1) return ((GPtrArray *)rows->pdata[0])->pdata[0];
  gboolean amp = FALSE;
  for (guint i = 0; i < rows->len; i++) if (((GPtrArray *)rows->pdata[i])->len > 1) amp = TRUE;
  if (!amp) a->sub_kind = A_GATHER;
  return a;
}

static Parser *parser_new(const char *tex, int len) {
  Parser *P = g_new0(Parser, 1);
  if (len < 0) len = strlen(tex);
  P->s = P->p = tex;
  P->e = tex + len;
  P->all = g_ptr_array_new_with_free_func(node_free);
  if (len > MAX_SRC || !g_utf8_validate(tex, len, NULL)) P->err = TRUE;
  return P;
}

static void parser_free(Parser *P) {
  g_ptr_array_unref(P->all);
  g_free(P->tag);
  g_free(P);
}

enum { I_GLYPH, I_RULE, I_PATH };
enum { P_PAREN_L, P_PAREN_R, P_BRACK_L, P_BRACK_R, P_BRACE_L, P_BRACE_R, P_VERT, P_DVERT, P_ANGLE_L, P_ANGLE_R,
       P_FLOOR_L, P_FLOOR_R, P_CEIL_L, P_CEIL_R, P_SLASH, P_BSLASH, P_SURD, P_HAT, P_TILDE, P_ARROW_R, P_ARROW_L,
       P_ARROW_LR, P_BRACE_O, P_BRACE_U, P_LINE, P_DARROW_R, P_DARROW_L, P_PAREN_O, P_CHECK, P_DBRACK_L, P_DBRACK_R };

typedef struct {
  int kind;
  double x, y, w, h;
  double sx, sy;
  double size;
  int face;
  int path;
  const char *text;
  guint32 color;
  gboolean colored;
} Item;

typedef struct {
  double w, h, d, italic;
  GArray *items;
  int cls;
  gboolean single;
  gboolean bigop;
} Box;

typedef struct {
  double px;
  PangoContext *pc;
  int items;
  gboolean err;
  GHashTable *cache;
} Lay;

typedef struct { double adv, top, bottom, left, right; } Metric;

static Box *box_new(void) {
  Box *b = g_new0(Box, 1);
  b->items = g_array_new(FALSE, FALSE, sizeof(Item));
  b->cls = C_ORD;
  return b;
}

static void box_free(Box *b) {
  if (!b) return;
  g_array_unref(b->items);
  g_free(b);
}

static void box_put(Lay *L, Box *dst, const Box *src, double dx, double dy) {
  if ((L->items += src->items->len) > MAX_ITEMS) { L->err = TRUE; return; }
  for (guint i = 0; i < src->items->len; i++) {
    Item it = g_array_index(src->items, Item, i);
    it.x += dx;
    it.y += dy;
    g_array_append_val(dst->items, it);
  }
}

static void box_tint(Box *b, guint32 color) {
  for (guint i = 0; i < b->items->len; i++) {
    Item *it = &g_array_index(b->items, Item, i);
    if (!it->colored) { it->colored = TRUE; it->color = color; }
  }
}

static void add_rule(Box *b, double x, double y, double w, double h) {
  Item it = {I_RULE, x, y, w, h};
  g_array_append_val(b->items, it);
}

static void add_path(Box *b, int path, double x, double y, double w, double h, double stroke) {
  Item it = {I_PATH, x, y, w, h, 1, 1, stroke};
  it.path = path;
  g_array_append_val(b->items, it);
}

static const char *intern(const char *s) { return g_intern_string(s); }

static PangoFontDescription *face_font(int face, double size) {
  PangoFontDescription *fd = pango_font_description_from_string(
    face & T_MONO ? MONO_FAMILY : face & T_SANS ? "DejaVu Sans, sans-serif" : face & T_MATH ? MATH_FAMILY : TEXT_FAMILY);
  pango_font_description_set_absolute_size(fd, MAX(1, size) * PANGO_SCALE);
  if (face & T_BOLD) pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
  if (face & T_ITALIC) pango_font_description_set_style(fd, PANGO_STYLE_ITALIC);
  return fd;
}

static Metric measure(Lay *L, const char *text, int face, double size) {
  char *key = g_strdup_printf("%d|%.3f|%s", face, size, text);
  Metric *m = g_hash_table_lookup(L->cache, key);
  if (m) { g_free(key); return *m; }
  PangoLayout *pl = pango_layout_new(L->pc);
  PangoFontDescription *fd = face_font(face, size);
  pango_layout_set_font_description(pl, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(pl, text, -1);
  PangoRectangle ink, log;
  pango_layout_get_extents(pl, &ink, &log);
  double base = pango_layout_get_baseline(pl) / (double)PANGO_SCALE;
  m = g_new(Metric, 1);
  m->adv = log.width / (double)PANGO_SCALE;
  if (ink.width <= 0 || ink.height <= 0) { m->top = m->bottom = 0; m->left = 0; m->right = m->adv; }
  else {
    m->top = ink.y / (double)PANGO_SCALE - base;
    m->bottom = (ink.y + ink.height) / (double)PANGO_SCALE - base;
    m->left = ink.x / (double)PANGO_SCALE;
    m->right = (ink.x + ink.width) / (double)PANGO_SCALE;
  }
  g_object_unref(pl);
  g_hash_table_insert(L->cache, key, m);
  return *m;
}

static double XH = .45, AXIS = .25, RULE = .045;
static void constants(Lay *L) {
  static gboolean done;
  if (done) return;
  done = TRUE;
  Metric x = measure(L, "x", T_MATH, 100), minus = measure(L, "−", T_MATH, 100);
  if (x.bottom > x.top) XH = CLAMP(-x.top / 100, .35, .6);
  if (minus.bottom > minus.top) {
    AXIS = CLAMP(-(minus.top + minus.bottom) / 200, .18, .35);
    RULE = CLAMP((minus.bottom - minus.top) / 100, .03, .08);
  }
}

static double style_size(Lay *L, int style) { return L->px * (style <= 1 ? 1 : style == 2 ? .7 : .5); }

static Box *glyph_box(Lay *L, const char *text, int face, double size, double sx, double sy) {
  Box *b = box_new();
  Metric m = measure(L, text, face, size);
  b->w = m.adv * sx;
  b->h = MAX(0, -m.top) * sy;
  b->d = MAX(0, m.bottom) * sy;
  b->italic = MAX(0, m.right - m.adv) * sx;
  Item it = {I_GLYPH, 0, 0, 0, 0, sx, sy, size, face};
  it.text = intern(text);
  g_array_append_val(b->items, it);
  L->items++;
  return b;
}

static Box *layout(Lay *L, Node *n, int style, gboolean cramped);

static Box *layout_list_kids(Lay *L, GPtrArray *kids, int style, gboolean cramped, gboolean lead_ord);

static Box *layout_list(Lay *L, Node *n, int style, gboolean cramped) {
  Box *b = layout_list_kids(L, n->kids, style, cramped, FALSE);
  if (n->colored) box_tint(b, n->color);
  return b;
}

static int sup_style(int s) { return s <= 1 ? 2 : 3; }
static int num_style(int s) { return s == 0 ? 1 : s == 1 ? 2 : 3; }

static const signed char spacing[8][8] = {
   {  0,  1, -2, -3,  0,  0,  0, -1},
   {  1,  1,  0, -3,  0,  0,  0, -1},
   { -2, -2,  0,  0, -2,  0,  0, -2},
   { -3, -3,  0,  0, -3,  0,  0, -3},
   {  0,  0,  0,  0,  0,  0,  0,  0},
   {  0,  1, -2, -3,  0,  0,  0, -1},
   { -1, -1,  0, -1, -1, -1, -1, -1},
   { -1,  1, -2, -3, -1,  0, -1, -1}};

static Box *layout_list_kids(Lay *L, GPtrArray *kids, int style, gboolean cramped, gboolean lead_ord) {
  Box *out = box_new();
  if (!kids) return out;
  int n = kids->len;
  Box **boxes = g_new0(Box *, n + 1);
  int *cls = g_new0(int, n + 1);
  gboolean colored = FALSE;
  guint32 color = 0;
  int st = style;
  for (int i = 0; i < n && !L->err; i++) {
    Node *k = kids->pdata[i];
    if (k->kind == K_STYLE) { st = (int)k->num; cls[i] = C_NONE; continue; }
    if (k->kind == K_COLOR) { colored = k->colored; color = k->color; cls[i] = C_NONE; continue; }
    boxes[i] = layout(L, k, st, cramped);
    if (colored) box_tint(boxes[i], color);
    cls[i] = boxes[i]->cls;
  }
  int prev = lead_ord ? C_ORD : -1, prev_i = -1;
  for (int i = 0; i < n; i++) {
    if (cls[i] == C_NONE) continue;
    if (cls[i] == C_BIN && (prev < 0 || prev == C_BIN || prev == C_OP || prev == C_REL || prev == C_OPEN || prev == C_PUNCT)) cls[i] = C_ORD;
    if ((cls[i] == C_REL || cls[i] == C_CLOSE || cls[i] == C_PUNCT) && prev == C_BIN && prev_i >= 0) cls[prev_i] = C_ORD;
    prev = cls[i];
    prev_i = i;
  }
  if (prev == C_BIN && prev_i >= 0) cls[prev_i] = C_ORD;
  double x = 0, mu = style_size(L, style) / 18;
  prev = lead_ord ? C_ORD : -1;
  int first = -1, last = -1;
  for (int i = 0; i < n; i++) {
    if (!boxes[i]) continue;
    if (cls[i] != C_NONE) {
      if (prev >= 0) {
        int s = spacing[prev][cls[i]];
        if (s < 0) s = st >= 2 ? 0 : -s;
        x += (s == 1 ? 3 : s == 2 ? 4 : s == 3 ? 5 : 0) * mu;
      }
      prev = cls[i];
      if (first < 0) first = i;
      last = i;
    }
    box_put(L, out, boxes[i], x, 0);
    x += boxes[i]->w;
    out->h = MAX(out->h, boxes[i]->h);
    out->d = MAX(out->d, boxes[i]->d);
  }
  out->w = x;
  if (first >= 0 && first == last) { out->cls = cls[first]; out->italic = boxes[first]->italic; out->single = boxes[first]->single; out->bigop = boxes[first]->bigop; }
  else out->cls = C_ORD;
  for (int i = 0; i < n; i++) box_free(boxes[i]);
  g_free(boxes);
  g_free(cls);
  return out;
}

static Box *make_delim(Lay *L, const char *d, double need, int style, int cls) {
  double size = style_size(L, style), em = size, axis = AXIS * em;
  Box *b;
  if (!d || !strcmp(d, ".") || !*d) {
    b = box_new();
    b->w = .12 * em;
    b->cls = cls;
    return b;
  }
  Box *g = glyph_box(L, d, T_MATH, size, 1, 1);
  double nat = g->h + g->d;
  static const struct { const char *d; int l; double w; } shapes[] = {
    {"(", P_PAREN_L, .42}, {")", P_PAREN_R, .42}, {"[", P_BRACK_L, .36}, {"]", P_BRACK_R, .36}, {"{", P_BRACE_L, .5},
    {"}", P_BRACE_R, .5}, {"|", P_VERT, .3}, {"‖", P_DVERT, .45}, {"⟨", P_ANGLE_L, .4}, {"⟩", P_ANGLE_R, .4},
    {"⌊", P_FLOOR_L, .4}, {"⌋", P_FLOOR_R, .4}, {"⌈", P_CEIL_L, .4}, {"⌉", P_CEIL_R, .4}, {"/", P_SLASH, .5},
    {"\\", P_BSLASH, .5}, {"∖", P_BSLASH, .5}, {"∣", P_VERT, .3}, {"⟦", P_DBRACK_L, .45}, {"⟧", P_DBRACK_R, .45}};
  int shape = -1;
  double sw = .4;
  for (guint i = 0; i < G_N_ELEMENTS(shapes); i++) if (!strcmp(d, shapes[i].d)) { shape = shapes[i].l; sw = shapes[i].w; }
  if (need <= nat * 1.08 || need <= 0) {
    double shift = (g->h - g->d) / 2 - axis;
    b = box_new();
    box_put(L, b, g, 0, shift);
    b->w = g->w;
    b->h = g->h - shift;
    b->d = g->d + shift;
    box_free(g);
    b->cls = cls;
    return b;
  }
  b = box_new();
  double h = MIN(need, 60 * em);
  if (shape < 0) {
    double sy = h / MAX(nat, 1);
    Box *s = glyph_box(L, d, T_MATH, size, 1, sy);
    double shift = (s->h - s->d) / 2 - axis;
    box_put(L, b, s, 0, shift);
    b->w = s->w;
    box_free(s);
  } else {
    double w = (sw + MIN(h / em, 6) * (shape == P_PAREN_L || shape == P_PAREN_R || shape == P_BRACE_L || shape == P_BRACE_R ? .035 : .01)) * em;
    add_path(b, shape, 0, -axis - h / 2, w, h, MAX(RULE * em, .6));
    b->w = w;
  }
  b->h = axis + h / 2;
  b->d = h / 2 - axis;
  box_free(g);
  b->cls = cls;
  return b;
}

static Box *layout_frac(Lay *L, Node *n, int style, gboolean cramped) {
  if (n->sub_kind == 0) style = 0;
  else if (n->sub_kind == 1) style = 1;
  double em = style_size(L, style), th = n->num ? MAX(RULE * em, 1) : 0, axis = AXIS * em;
  Box *a = layout(L, n->a, num_style(style), cramped), *b = layout(L, n->b, num_style(style), TRUE);
  double u, v, phi;
  if (style == 0) { u = .677 * em; v = .686 * em; } else { u = (n->num ? .394 : .444) * em; v = .345 * em; }
  if (n->num) {
    phi = style == 0 ? 3 * th : th;
    double gn = (u - a->d) - (axis + th / 2);
    if (gn < phi) u += phi - gn;
    double gd = (axis - th / 2) - (b->h - v);
    if (gd < phi) v += phi - gd;
  } else {
    phi = (style == 0 ? 7 : 3) * RULE * em;
    double clr = (u - a->d) - (b->h - v);
    if (clr < phi) { u += (phi - clr) / 2; v += (phi - clr) / 2; }
  }
  double pad = .12 * em, W = MAX(a->w, b->w);
  Box *f = box_new();
  box_put(L, f, a, pad + (W - a->w) / 2, -u);
  box_put(L, f, b, pad + (W - b->w) / 2, v);
  if (n->num) add_rule(f, pad, -axis - th / 2, W, th);
  f->w = W + 2 * pad;
  f->h = u + a->h;
  f->d = v + b->d;
  f->cls = C_INNER;
  box_free(a);
  box_free(b);
  return f;
}

static Box *layout_sqrt(Lay *L, Node *n, int style, gboolean cramped) {
  double em = style_size(L, style), th = MAX(RULE * em, 1);
  Box *body = layout(L, n->a, style, TRUE);
  double clr = th + (style == 0 ? XH * em : th) / 4;
  double inner = MAX(body->h, XH * em) + clr + MAX(body->d, 0), total = inner + th;
  double sw = (.56 + MIN(total / em, 4) * .05) * em;
  Box *b = box_new();
  double top = -(MAX(body->h, XH * em) + clr + th), bottom = MAX(body->d, 0), S = bottom - top;
  double x0 = 0;
  Box *idx = NULL;
  if (n->b && n->b->kids && n->b->kids->len) {
    idx = layout(L, n->b, 3, TRUE);
    x0 = MAX(0, .1 * em + idx->w - .5 * sw);
    double y = top + .4 * S - idx->d;
    box_put(L, b, idx, x0 + .5 * sw - idx->w, y);
  }
  (void)total;
  add_path(b, P_SURD, x0, top, sw, S, th);
  add_rule(b, x0 + sw - th * .5, top, body->w + .12 * em + th * .5, th);
  box_put(L, b, body, x0 + sw + .06 * em, 0);
  b->w = x0 + sw + body->w + .12 * em;
  b->h = -top;
  b->d = bottom + th * .5;
  if (idx) b->h = MAX(b->h, -(top + .4 * S - idx->d) + idx->h);
  box_free(idx);
  box_free(body);
  return b;
}

static Box *layout_leftright(Lay *L, Node *n, int style, gboolean cramped) {
  int segs = n->kids->len;
  Box **body = g_new0(Box *, segs);
  double h = 0, d = 0, em = style_size(L, style), axis = AXIS * em;
  for (int i = 0; i < segs; i++) {
    body[i] = layout(L, n->kids->pdata[i], style, cramped);
    h = MAX(h, body[i]->h);
    d = MAX(d, body[i]->d);
  }
  double need;
  if (n->sub_kind == 1) need = style == 0 ? 2.39 * em : 1.01 * em * 1.2;
  else {
    double m = MAX(h - axis, d + axis);
    need = MAX(2 * m * .901, 2 * m - .5 * em);
  }
  Box *out = box_new();
  double x = 0;
  for (int i = 0; i <= segs; i++) {
    const char *dl = i < (int)n->delims->len ? n->delims->pdata[i] : ".";
    Box *db = make_delim(L, dl, need, style, i == 0 ? C_OPEN : i == segs ? C_CLOSE : C_REL);
    if (i > 0 && i < segs) x += .12 * em;
    box_put(L, out, db, x, 0);
    x += db->w;
    if (i > 0 && i < segs) x += .12 * em;
    out->h = MAX(out->h, db->h);
    out->d = MAX(out->d, db->d);
    box_free(db);
    if (i < segs) {
      box_put(L, out, body[i], x, 0);
      x += body[i]->w;
      out->h = MAX(out->h, body[i]->h);
      out->d = MAX(out->d, body[i]->d);
      box_free(body[i]);
    }
  }
  g_free(body);
  out->w = x;
  out->cls = C_INNER;
  return out;
}

static Box *layout_accent(Lay *L, Node *n, int style, gboolean cramped) {
  double em = style_size(L, style), th = MAX(RULE * em, 1);
  int k = n->sub_kind;
  Box *base = layout(L, n->a, style, k == 4 || k == 11 || k >= 12 ? cramped : TRUE);
  Box *b = box_new();
  box_put(L, b, base, 0, 0);
  b->w = base->w;
  b->h = base->h;
  b->d = base->d;
  b->italic = base->italic;
  b->cls = n->cls;
  double skew = base->single ? MIN(base->italic * .6 + .02 * em, .15 * em) : 0;
  double top = MAX(base->h, XH * em);
  if (k == 0 || k == 1) {
    double sz = k == 1 ? em * .8 : em;
    Metric m = measure(L, n->text, T_MATH, sz);
    double gap = .07 * em;
    double yb = -(top + gap) - m.bottom;
    double gx = (base->w - (m.left + m.right)) / 2 + skew;
    if (k == 1 && base->w > .8 * em) {
      add_path(b, P_ARROW_R, 0, -(top + gap + .28 * em), base->w, .28 * em, th);
      b->h = top + gap + .28 * em;
    } else {
      Item it = {I_GLYPH, gx, yb, 0, 0, 1, 1, sz, T_MATH};
      it.text = intern(n->text);
      g_array_append_val(b->items, it);
      b->h = MAX(b->h, -(yb + m.top));
    }
  } else if (k == 2) {
    double w = base->single ? MAX(.42 * em, MIN(base->w * .9, base->w - .04 * em)) : base->w;
    add_rule(b, (base->w - w) / 2 + skew, -(top + .1 * em + th), w, th);
    b->h = top + .1 * em + th;
  } else if (k == 3) {
    add_rule(b, 0, -(base->h + 3 * th + th), base->w, th);
    b->h = base->h + 5 * th;
  } else if (k == 4) {
    add_rule(b, 0, base->d + 3 * th, base->w, th);
    b->d = base->d + 5 * th;
  } else if (k == 5 || k == 6 || k == 15 || k == 16) {
    double hh = MIN(.18 + base->w / em * .03, .3) * em;
    int p = k == 5 ? P_HAT : k == 6 ? P_TILDE : k == 15 ? P_PAREN_O : P_CHECK;
    add_path(b, p, skew * .5, -(top + .1 * em + hh), base->w, hh, th);
    b->h = top + .1 * em + hh;
  } else if (k == 7 || k == 8 || k == 9) {
    double hh = .3 * em;
    add_path(b, k == 7 ? P_ARROW_R : k == 8 ? P_ARROW_L : P_ARROW_LR, 0, -(base->h + .12 * em + hh), base->w, hh, th);
    b->h = base->h + .12 * em + hh;
  } else if (k == 13 || k == 14 || k == 12) {
    double hh = k == 12 ? .18 * em : .3 * em;
    add_path(b, k == 13 ? P_ARROW_R : k == 14 ? P_ARROW_L : P_TILDE, 0, base->d + .12 * em, base->w, hh, th);
    b->d = base->d + .12 * em + hh;
  } else if (k == 10 || k == 11) {
    double hh = MIN(.22 + base->w / em * .02, .45) * em;
    if (k == 10) { add_path(b, P_BRACE_O, 0, -(base->h + .12 * em + hh), base->w, hh, th); b->h = base->h + .12 * em + hh; }
    else { add_path(b, P_BRACE_U, 0, base->d + .12 * em, base->w, hh, th); b->d = base->d + .12 * em + hh; }
    b->bigop = TRUE;
  }
  box_free(base);
  return b;
}

static Box *limits_box(Lay *L, Box *base, Box *sup, Box *sub, int style) {
  double em = style_size(L, style);
  double W = base->w;
  if (sup) W = MAX(W, sup->w);
  if (sub) W = MAX(W, sub->w);
  Box *b = box_new();
  box_put(L, b, base, (W - base->w) / 2, 0);
  b->h = base->h;
  b->d = base->d;
  if (sup) {
    double gap = MAX(.111 * em, .2 * em - sup->d);
    double y = -(base->h + gap + sup->d);
    box_put(L, b, sup, (W - sup->w) / 2 + base->italic / 2, y);
    b->h = base->h + gap + sup->d + sup->h + .1 * em;
  }
  if (sub) {
    double gap = MAX(.167 * em, .6 * em - sub->h);
    double y = base->d + gap + sub->h;
    box_put(L, b, sub, (W - sub->w) / 2 - base->italic / 2, y);
    b->d = base->d + gap + sub->h + sub->d + .1 * em;
  }
  b->w = W;
  b->cls = base->cls;
  return b;
}

static Box *layout_scripts(Lay *L, Node *n, Box *base, int style, gboolean cramped) {
  double em = style_size(L, style);
  int ss = sup_style(style);
  Box *sup = n->sup ? layout(L, n->sup, ss, cramped) : NULL;
  Box *sub = n->sub ? layout(L, n->sub, ss, TRUE) : NULL;
  gboolean lim = (n->cls == C_OP || base->bigop) && (n->limits == 1 || (n->limits == -1 && n->deflimits && style == 0));
  if (lim) {
    Box *b = limits_box(L, base, sup, sub, style);
    box_free(sup);
    box_free(sub);
    box_free(base);
    return b;
  }
  double sem = style_size(L, ss), xh = XH * em, th = RULE * em;
  double u = 0, v = 0;
  if (!base->single || base->bigop) { u = base->h - .386 * sem; v = base->d + .05 * sem; }
  if (u < 0) u = 0;
  if (sup) {
    double p = style == 0 ? .413 : cramped ? .289 : .363;
    u = MAX(u, MAX(p * em, sup->d + .25 * xh));
  }
  if (sub && !sup) v = MAX(v, MAX(.15 * em, sub->h - .8 * xh));
  if (sub && sup) {
    v = MAX(v, .247 * em);
    double gap = (u - sup->d) - (sub->h - v);
    if (gap < 4 * th) v += 4 * th - gap;
    double psi = .8 * xh - (u - sup->d);
    if (psi > 0) { u += psi; v -= psi; }
  }
  Box *b = box_new();
  box_put(L, b, base, 0, 0);
  b->h = base->h;
  b->d = base->d;
  double w = base->w, ital = base->italic;
  double end = w;
  if (sup) {
    double x = w + ital;
    box_put(L, b, sup, x, -u);
    b->h = MAX(b->h, u + sup->h);
    end = MAX(end, x + sup->w);
  }
  if (sub) {
    double x = w - (base->bigop && n->integral ? ital : 0);
    box_put(L, b, sub, x, v);
    b->d = MAX(b->d, v + sub->d);
    end = MAX(end, x + sub->w);
  }
  b->w = end + .05 * em;
  b->cls = base->cls;
  box_free(sup);
  box_free(sub);
  box_free(base);
  return b;
}

static Box *layout_array(Lay *L, Node *n, int style, gboolean cramped) {
  int kind = n->sub_kind;
  int cs = n->num < 0 ? 0 : (int)n->num;
  if (kind == A_ALIGN || kind == A_GATHER) cs = 0;
  if (kind == A_SUBSTACK || cs == 2) cs = MAX(style, 2);
  if (kind == A_MATRIX || kind == A_ARRAY || kind == A_CASES) cs = cs == 0 ? 0 : MAX(cs, style == 0 ? 1 : style);
  double em = style_size(L, style), cem = style_size(L, cs), axis = AXIS * em;
  int rows = n->kids->len, cols = 0;
  for (int r = 0; r < rows; r++) cols = MAX(cols, (int)((GPtrArray *)n->kids->pdata[r])->len);
  if ((gint64)rows * cols > 20000) { L->err = TRUE; return box_new(); }
  Box **cell = g_new0(Box *, rows * cols + 1);
  double *colw = g_new0(double, cols + 1), *rh = g_new0(double, rows + 1), *rd = g_new0(double, rows + 1);
  char *al = g_new0(char, cols + 1);
  gboolean *vline = g_new0(gboolean, cols + 2);
  {
    int c = 0;
    for (const char *q = n->spec; *q && c <= cols; q++) {
      if (*q == '|') vline[c] = TRUE;
      else if (c < cols) al[c++] = *q;
    }
    for (int i = 0; i < cols; i++) if (!al[i]) {
      if (kind == A_ALIGN) al[i] = i % 2 ? 'l' : 'r';
      else if (kind == A_CASES) al[i] = 'l';
      else al[i] = kind == A_ARRAY && *n->spec ? 'l' : 'c';
    }
  }
  double strut_h = (kind == A_SUBSTACK ? .7 : .84) * cem, strut_d = (kind == A_SUBSTACK ? .25 : .36) * cem;
  if (kind == A_ALIGN || kind == A_GATHER) { strut_h = .84 * cem; strut_d = .36 * cem; }
  for (int r = 0; r < rows && !L->err; r++) {
    GPtrArray *row = n->kids->pdata[r];
    rh[r] = strut_h;
    rd[r] = strut_d;
    for (int c = 0; c < (int)row->len; c++) {
      Node *k = row->pdata[c];
      Box *b = layout_list_kids(L, k->kids, cs, cramped, kind == A_ALIGN && c % 2 == 1);
      if (k->colored) box_tint(b, k->color);
      cell[r * cols + c] = b;
      colw[c] = MAX(colw[c], b->w);
      rh[r] = MAX(rh[r], b->h);
      rd[r] = MAX(rd[r], b->d);
    }
  }
  double *gapl = g_new0(double, cols + 1);
  for (int c = 1; c < cols; c++) {
    if (kind == A_ALIGN) gapl[c] = c % 2 ? 0 : 1.5 * em;
    else if (kind == A_CASES) gapl[c] = 1 * em;
    else gapl[c] = (kind == A_SUBSTACK ? .5 : 1) * em;
  }
  double outer = kind == A_ARRAY ? .5 * em : 0;
  double jot = kind == A_ALIGN || kind == A_GATHER ? .25 * em : kind == A_CASES ? .1 * em : 0;
  double total = 0;
  for (int r = 0; r < rows; r++) total += rh[r] + rd[r] + (r < rows - 1 ? jot + g_array_index(n->rowgap, double, r) * em : 0);
  Box *out = box_new();
  double width = outer;
  double *colx = g_new0(double, cols + 1);
  for (int c = 0; c < cols; c++) { width += gapl[c]; colx[c] = width; width += colw[c]; }
  width += outer;
  double y = -total / 2 - axis;
  double th = MAX(RULE * em, 1);
  for (int r = 0; r < rows; r++) {
    for (guint i = 0; i < n->hlines->len; i++) if (g_array_index(n->hlines, int, i) == r) add_rule(out, 0, y - th / 2, width, th);
    double base = y + rh[r];
    for (int c = 0; c < cols; c++) {
      Box *b = cell[r * cols + c];
      if (!b) continue;
      double x = colx[c] + (al[c] == 'r' ? colw[c] - b->w : al[c] == 'c' ? (colw[c] - b->w) / 2 : 0);
      box_put(L, out, b, x, base);
    }
    y = base + rd[r] + (r < rows - 1 ? jot + g_array_index(n->rowgap, double, r) * em : 0);
  }
  for (guint i = 0; i < n->hlines->len; i++) if (g_array_index(n->hlines, int, i) >= rows) add_rule(out, 0, y - th / 2, width, th);
  for (int c = 0; c <= cols; c++)
    if (vline[c]) {
      double x = c == 0 ? 0 : c >= cols ? width - th : colx[c] - gapl[c] / 2;
      add_rule(out, x, -total / 2 - axis, th, total);
    }
  out->w = width;
  out->h = total / 2 + axis;
  out->d = total / 2 - axis;
  out->cls = C_ORD;
  for (int i = 0; i < rows * cols; i++) box_free(cell[i]);
  g_free(cell); g_free(colw); g_free(rh); g_free(rd); g_free(al); g_free(vline); g_free(gapl); g_free(colx);
  return out;
}

static Box *layout_xarrow(Lay *L, Node *n, int style, gboolean cramped) {
  double em = style_size(L, style), th = MAX(RULE * em, 1);
  Box *up = n->sup ? layout(L, n->sup, sup_style(style), cramped) : NULL, *dn = n->sub ? layout(L, n->sub, sup_style(style), TRUE) : NULL;
  double w = MAX(1.6 * em, MAX(up ? up->w : 0, dn ? dn->w : 0) + .9 * em);
  Box *b = box_new();
  double axis = AXIS * em, hh = .32 * em;
  int p = n->sub_kind == 1 ? P_ARROW_L : n->sub_kind == 2 ? P_DARROW_R : n->sub_kind == 3 ? P_DARROW_L : n->sub_kind == 4 ? P_ARROW_LR : P_ARROW_R;
  add_path(b, p, .1 * em, -axis - hh / 2, w, hh, th);
  b->h = axis + hh / 2;
  b->d = MAX(0, hh / 2 - axis);
  if (up) { box_put(L, b, up, .1 * em + (w - up->w) / 2, -(axis + hh / 2 + .1 * em + up->d)); b->h = axis + hh / 2 + .1 * em + up->d + up->h; }
  if (dn) { box_put(L, b, dn, .1 * em + (w - dn->w) / 2, -axis + hh / 2 + .12 * em + dn->h); b->d = MAX(b->d, -axis + hh / 2 + .12 * em + dn->h + dn->d); }
  b->w = w + .2 * em;
  b->cls = C_REL;
  box_free(up);
  box_free(dn);
  return b;
}

static Box *layout_nucleus(Lay *L, Node *n, int style, gboolean cramped) {
  double em = style_size(L, style);
  switch (n->kind) {
  case K_SYM: {
    if (n->sub_kind == 1) {
      double sx = 1, sy = 1, sz = em;
      if (n->integral) { if (style == 0) { sy = 2.0; sx = 1.3; } else { sy = 1.3; sx = 1.1; } }
      else sz = em * (style == 0 ? 1.5 : 1.1);
      Box *g = glyph_box(L, n->text, T_MATH, sz, sx, sy);
      double shift = (g->h - g->d) / 2 - AXIS * em;
      Box *b = box_new();
      box_put(L, b, g, 0, shift);
      b->w = g->w;
      b->h = g->h - shift;
      b->d = g->d + shift;
      b->italic = g->italic;
      b->bigop = TRUE;
      b->single = TRUE;
      box_free(g);
      return b;
    }
    Box *b = glyph_box(L, n->text, n->face, em, 1, 1);
    b->single = TRUE;
    return b;
  }
  case K_TEXT: {
    if (!*n->text) { Box *b = box_new(); return b; }
    Box *b = glyph_box(L, n->text, n->face, em, 1, 1);
    if (n->face != T_MATH) b->italic = 0;
    return b;
  }
  case K_LIST: return layout_list(L, n, style, cramped);
  case K_FRAC: return layout_frac(L, n, style, cramped);
  case K_SQRT: return layout_sqrt(L, n, style, cramped);
  case K_LEFTRIGHT: return layout_leftright(L, n, style, cramped);
  case K_BIGDELIM: return make_delim(L, n->text, n->num * em, style, n->cls);
  case K_ACCENT: return layout_accent(L, n, style, cramped);
  case K_SPACE: { Box *b = box_new(); b->w = n->num * em; b->cls = C_NONE; return b; }
  case K_ARRAY: return layout_array(L, n, style, cramped);
  case K_XARROW: return layout_xarrow(L, n, style, cramped);
  case K_BOX: {
    Box *a = layout(L, n->a, style, cramped), *b = box_new();
    double pad = .25 * em, th = MAX(RULE * em, 1);
    box_put(L, b, a, pad + th, 0);
    b->w = a->w + 2 * (pad + th);
    b->h = a->h + pad + th;
    b->d = a->d + pad + th;
    add_rule(b, 0, -b->h, b->w, th);
    add_rule(b, 0, b->d - th, b->w, th);
    add_rule(b, 0, -b->h, th, b->h + b->d);
    add_rule(b, b->w - th, -b->h, th, b->h + b->d);
    box_free(a);
    return b;
  }
  case K_PHANTOM: {
    Box *a = layout(L, n->a, style, cramped), *b = box_new();
    b->w = n->sub_kind == 2 ? 0 : a->w;
    b->h = n->sub_kind == 1 ? 0 : a->h;
    b->d = n->sub_kind == 1 ? 0 : a->d;
    box_free(a);
    return b;
  }
  case K_SMASH: {
    Box *b = layout(L, n->a, style, cramped);
    b->h = b->d = 0;
    return b;
  }
  case K_OVERUNDER: {
    Box *base = layout(L, n->a, style, cramped);
    Box *up = n->sup ? layout(L, n->sup, sup_style(style), cramped) : NULL, *dn = n->sub ? layout(L, n->sub, sup_style(style), TRUE) : NULL;
    double cls = n->cls;
    base->italic = 0;
    Box *b = limits_box(L, base, up, dn, style);
    b->cls = cls;
    box_free(base);
    box_free(up);
    box_free(dn);
    return b;
  }
  case K_CANCEL: {
    Box *b = layout(L, n->a, style, cramped);
    double th = MAX(RULE * em, 1);
    if (n->sub_kind == 3) add_path(b, P_LINE, 0, -AXIS * em, b->w, 0, th);
    else {
      if (n->sub_kind != 1) add_path(b, P_LINE, 0, b->d, b->w, -(b->h + b->d), th);
      if (n->sub_kind != 0) add_path(b, P_LINE, 0, -b->h, b->w, b->h + b->d, th);
    }
    return b;
  }
  case K_NOT: {
    Box *b = layout(L, n->a, style, cramped);
    double th = MAX(RULE * em, 1), h = .9 * em;
    add_path(b, P_LINE, b->w / 2 + .15 * em, -AXIS * em - h / 2, -.3 * em, h, th);
    return b;
  }
  default: return box_new();
  }
}

static Box *layout(Lay *L, Node *n, int style, gboolean cramped) {
  if (!n || L->err) return box_new();
  Box *b = layout_nucleus(L, n, style, cramped);
  if (n->kind == K_LIST && n->group && n->cls == C_ORD) { b->cls = C_ORD; if (n->kids->len != 1) b->single = FALSE; }
  else if (n->kind != K_SYM && n->kind != K_SPACE && n->kind != K_STYLE && n->kind != K_COLOR) b->cls = n->cls;
  if (n->kind == K_SYM) b->cls = n->cls;
  if (n->kind == K_TEXT && n->cls == C_OP) b->bigop = TRUE, b->single = FALSE;
  if (n->sup || n->sub) {
    if (n->kind == K_OVERUNDER || n->kind == K_XARROW) return b;
    b = layout_scripts(L, n, b, style, cramped);
  }
  if (b->w > MAX_EXTENT || b->h + b->d > MAX_EXTENT) L->err = TRUE;
  return b;
}

struct OdMath {
  Box *box;
  gboolean failed;
  double px;
};

static PangoContext *measure_context(void) {
  static PangoContext *pc;
  if (!pc) {
    pc = pango_font_map_create_context(pango_cairo_font_map_get_default());
    pango_context_set_round_glyph_positions(pc, FALSE);
    cairo_font_options_t *fo = cairo_font_options_create();
    cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
    pango_cairo_context_set_font_options(pc, fo);
    cairo_font_options_destroy(fo);
  }
  return pc;
}

static Box *source_box(Lay *L, const char *tex, int len, double px) {
  char *s = g_utf8_make_valid(tex, MIN(len, 400));
  for (char *q = s; *q; q++) if (*q == '\n' || *q == '\t') *q = ' ';
  char *trim = g_strstrip(s);
  Box *b = glyph_box(L, *trim ? trim : "?", T_MONO, px * .86, 1, 1);
  g_free(s);
  return b;
}

OdMath *od_math_new(const char *tex, int len, gboolean display, double px) {
  if (len < 0) len = tex ? strlen(tex) : 0;
  OdMath *m = g_new0(OdMath, 1);
  m->px = px = CLAMP(px, 4, 400);
  Lay L = {px, measure_context(), 0, FALSE, g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free)};
  constants(&L);
  Parser *P = parser_new(tex ? tex : "", len);
  Node *root = P->err ? NULL : parse_root(P);
  if (!P->err && root) {
    m->box = layout(&L, root, display ? 0 : 1, FALSE);
    if (P->tag && display && !L.err) {
      Box *t = glyph_box(&L, P->tag, T_RM, px, 1, 1), *b = box_new();
      box_put(&L, b, m->box, 0, 0);
      box_put(&L, b, t, m->box->w + 2 * px, 0);
      b->w = m->box->w + 2 * px + t->w;
      b->h = MAX(m->box->h, t->h);
      b->d = MAX(m->box->d, t->d);
      box_free(m->box);
      box_free(t);
      m->box = b;
    }
  }
  if (P->err || L.err || !m->box) {
    box_free(m->box);
    L.err = FALSE;
    m->box = source_box(&L, tex ? tex : "", len, px);
    m->failed = TRUE;
  }
  parser_free(P);
  g_hash_table_unref(L.cache);
  return m;
}

void od_math_free(OdMath *m) {
  if (!m) return;
  box_free(m->box);
  g_free(m);
}

gboolean od_math_failed(const OdMath *m) { return m->failed; }

void od_math_extents(const OdMath *m, double *w, double *a, double *d) {
  if (w) *w = m->box->w;
  if (a) *a = m->box->h;
  if (d) *d = m->box->d;
}

static void draw_path(cairo_t *cr, const Item *it) {
  double x = it->x, y = it->y, w = it->w, h = it->h, t = it->size;
  cairo_save(cr);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  switch (it->path) {
  case P_PAREN_L: case P_PAREN_R: {
    gboolean r = it->path == P_PAREN_R;
    double outer = r ? x + w * .82 : x + w * .18, tip = r ? x + w * .18 : x + w * .82;
    double thick = MIN(t * 2.1, w * .32), cx = (outer - tip) / .75 + tip, cxi = (outer + (r ? -thick : thick) - tip) / .75 + tip;
    cairo_move_to(cr, tip, y);
    cairo_curve_to(cr, cx, y + h * .2, cx, y + h * .8, tip, y + h);
    cairo_line_to(cr, tip + (r ? -t * .25 : t * .25), y + h);
    cairo_curve_to(cr, cxi, y + h * .8, cxi, y + h * .2, tip + (r ? -t * .25 : t * .25), y);
    cairo_close_path(cr);
    cairo_fill(cr);
    break;
  }
  case P_PAREN_O: {
    cairo_set_line_width(cr, t);
    cairo_move_to(cr, x, y + h);
    cairo_curve_to(cr, x + w * .2, y, x + w * .8, y, x + w, y + h);
    cairo_stroke(cr);
    break;
  }
  case P_BRACK_L: case P_BRACK_R: case P_FLOOR_L: case P_FLOOR_R: case P_CEIL_L: case P_CEIL_R:
  case P_DBRACK_L: case P_DBRACK_R: {
    gboolean r = it->path == P_BRACK_R || it->path == P_FLOOR_R || it->path == P_CEIL_R || it->path == P_DBRACK_R;
    gboolean top = it->path != P_FLOOR_L && it->path != P_FLOOR_R, bot = it->path != P_CEIL_L && it->path != P_CEIL_R;
    double bw = t * 1.15, stem = r ? x + w * .7 - bw : x + w * .3, arm = w * .5;
    cairo_rectangle(cr, stem, y, bw, h);
    if (it->path == P_DBRACK_L || it->path == P_DBRACK_R) cairo_rectangle(cr, stem + (r ? -t * 2.2 : t * 2.2), y, bw * .8, h);
    if (top) cairo_rectangle(cr, r ? stem + bw - arm : stem, y, arm, t);
    if (bot) cairo_rectangle(cr, r ? stem + bw - arm : stem, y + h - t, arm, t);
    cairo_fill(cr);
    break;
  }
  case P_VERT: cairo_rectangle(cr, x + w / 2 - t * .55, y, t * 1.1, h); cairo_fill(cr); break;
  case P_DVERT:
    cairo_rectangle(cr, x + w * .3 - t * .55, y, t * 1.1, h);
    cairo_rectangle(cr, x + w * .7 - t * .55, y, t * 1.1, h);
    cairo_fill(cr);
    break;
  case P_BRACE_L: case P_BRACE_R: {
    gboolean r = it->path == P_BRACE_R;
    double s = r ? -1 : 1, x0 = r ? x + w * .2 : x + w * .8, xm = x + w / 2, xt = r ? x + w * .82 : x + w * .18;
    double q = MIN(w * .35, h * .12);
    cairo_set_line_width(cr, t * 1.25);
    cairo_move_to(cr, x0, y);
    cairo_curve_to(cr, xm, y, xm, y, xm, y + q);
    cairo_line_to(cr, xm, y + h / 2 - q);
    cairo_curve_to(cr, xm, y + h / 2, xm, y + h / 2, xt, y + h / 2);
    cairo_curve_to(cr, xm, y + h / 2, xm, y + h / 2, xm, y + h / 2 + q);
    cairo_line_to(cr, xm, y + h - q);
    cairo_curve_to(cr, xm, y + h, xm, y + h, x0, y + h);
    cairo_stroke(cr);
    (void)s;
    break;
  }
  case P_BRACE_O: case P_BRACE_U: {
    gboolean o = it->path == P_BRACE_O;
    double y0 = o ? y + h : y, ym = y + h / 2, yt = o ? y : y + h, q = MIN(h * .5, w * .12);
    cairo_set_line_width(cr, t * 1.2);
    cairo_move_to(cr, x, y0);
    cairo_curve_to(cr, x, ym, x, ym, x + q, ym);
    cairo_line_to(cr, x + w / 2 - q, ym);
    cairo_curve_to(cr, x + w / 2, ym, x + w / 2, ym, x + w / 2, yt);
    cairo_curve_to(cr, x + w / 2, ym, x + w / 2, ym, x + w / 2 + q, ym);
    cairo_line_to(cr, x + w - q, ym);
    cairo_curve_to(cr, x + w, ym, x + w, ym, x + w, y0);
    cairo_stroke(cr);
    break;
  }
  case P_ANGLE_L: case P_ANGLE_R: {
    gboolean r = it->path == P_ANGLE_R;
    cairo_set_line_width(cr, t * 1.1);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
    cairo_move_to(cr, r ? x + w * .2 : x + w * .8, y);
    cairo_line_to(cr, r ? x + w * .8 : x + w * .2, y + h / 2);
    cairo_line_to(cr, r ? x + w * .2 : x + w * .8, y + h);
    cairo_stroke(cr);
    break;
  }
  case P_SLASH: case P_BSLASH:
    cairo_set_line_width(cr, t * 1.1);
    cairo_move_to(cr, it->path == P_SLASH ? x + w * .85 : x + w * .15, y);
    cairo_line_to(cr, it->path == P_SLASH ? x + w * .15 : x + w * .85, y + h);
    cairo_stroke(cr);
    break;
  case P_SURD: {
    double bot = y + h, mid = bot - MIN(h * .45, w * .9);
    cairo_set_line_width(cr, t * .95);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
    cairo_move_to(cr, x + w * .05, mid + w * .1);
    cairo_line_to(cr, x + w * .22, mid - w * .03);
    cairo_stroke(cr);
    cairo_move_to(cr, x + w * .2, mid - w * .05);
    cairo_line_to(cr, x + w * .45, bot);
    cairo_line_to(cr, x + w * .45 + t * .9, bot - t * 1.4);
    cairo_line_to(cr, x + w * .2 + t * 1.4, mid - w * .09);
    cairo_close_path(cr);
    cairo_fill(cr);
    cairo_move_to(cr, x + w * .45 + t * .4, bot);
    cairo_line_to(cr, x + w - t * .5, y + t * .5);
    cairo_stroke(cr);
    break;
  }
  case P_HAT: case P_CHECK: {
    gboolean c = it->path == P_CHECK;
    cairo_set_line_width(cr, t);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
    cairo_move_to(cr, x + w * .04, c ? y : y + h);
    cairo_line_to(cr, x + w / 2, c ? y + h : y);
    cairo_line_to(cr, x + w * .96, c ? y : y + h);
    cairo_stroke(cr);
    break;
  }
  case P_TILDE:
    cairo_set_line_width(cr, t * 1.1);
    cairo_move_to(cr, x + w * .03, y + h * .8);
    cairo_curve_to(cr, x + w * .25, y - h * .4, x + w * .5, y + h * 1.2, x + w * .97, y + h * .1);
    cairo_stroke(cr);
    break;
  case P_ARROW_R: case P_ARROW_L: case P_ARROW_LR: case P_DARROW_R: case P_DARROW_L: {
    double my = y + h / 2, hd = MIN(h * .5, w * .3);
    gboolean left = it->path == P_ARROW_L || it->path == P_ARROW_LR || it->path == P_DARROW_L;
    gboolean right = it->path == P_ARROW_R || it->path == P_ARROW_LR || it->path == P_DARROW_R;
    gboolean dbl = it->path == P_DARROW_R || it->path == P_DARROW_L;
    cairo_set_line_width(cr, t);
    if (dbl) {
      cairo_move_to(cr, x + (left ? hd * .5 : 0), my - t * 1.3); cairo_line_to(cr, x + w - (right ? hd * .5 : 0), my - t * 1.3);
      cairo_move_to(cr, x + (left ? hd * .5 : 0), my + t * 1.3); cairo_line_to(cr, x + w - (right ? hd * .5 : 0), my + t * 1.3);
    } else { cairo_move_to(cr, x, my); cairo_line_to(cr, x + w, my); }
    if (right) { cairo_move_to(cr, x + w - hd, my - hd); cairo_line_to(cr, x + w, my); cairo_line_to(cr, x + w - hd, my + hd); }
    if (left) { cairo_move_to(cr, x + hd, my - hd); cairo_line_to(cr, x, my); cairo_line_to(cr, x + hd, my + hd); }
    cairo_stroke(cr);
    break;
  }
  case P_LINE:
    cairo_set_line_width(cr, t);
    cairo_move_to(cr, x, y);
    cairo_line_to(cr, x + w, y + h);
    cairo_stroke(cr);
    break;
  }
  cairo_restore(cr);
}

void od_math_draw(const OdMath *m, cairo_t *cr, double x0, double base) {
  cairo_pattern_t *ink = cairo_pattern_reference(cairo_get_source(cr));
  double alpha = 1;
  double r, g, b, a;
  if (cairo_pattern_get_rgba(ink, &r, &g, &b, &a) == CAIRO_STATUS_SUCCESS) alpha = a;
  GArray *items = m->box->items;
  for (guint i = 0; i < items->len; i++) {
    const Item *it = &g_array_index(items, Item, i);
    if (it->colored) cairo_set_source_rgba(cr, (it->color >> 16 & 255) / 255., (it->color >> 8 & 255) / 255., (it->color & 255) / 255., alpha);
    else cairo_set_source(cr, ink);
    if (it->kind == I_RULE) {
      cairo_rectangle(cr, x0 + it->x, base + it->y, it->w, it->h);
      cairo_fill(cr);
    } else if (it->kind == I_PATH) {
      Item moved = *it;
      moved.x += x0;
      moved.y += base;
      draw_path(cr, &moved);
    } else {
      PangoLayout *pl = pango_cairo_create_layout(cr);
      PangoFontDescription *fd = face_font(it->face, it->size);
      pango_layout_set_font_description(pl, fd);
      pango_font_description_free(fd);
      pango_layout_set_text(pl, it->text, -1);
      cairo_save(cr);
      cairo_translate(cr, x0 + it->x, base + it->y);
      if (it->sx != 1 || it->sy != 1) cairo_scale(cr, it->sx, it->sy);
      cairo_move_to(cr, 0, -pango_layout_get_baseline(pl) / (double)PANGO_SCALE);
      pango_cairo_show_layout(cr, pl);
      cairo_restore(cr);
      g_object_unref(pl);
    }
  }
  cairo_set_source(cr, ink);
  cairo_pattern_destroy(ink);
}

static void lin(GString *o, Node *n, int depth);

static gboolean simple(Node *n) {
  if (!n) return TRUE;
  if (n->kind == K_SYM || n->kind == K_TEXT) return !n->sup && !n->sub;
  if (n->kind == K_LIST) return n->kids->len <= 1 && (!n->kids->len || simple(n->kids->pdata[0]));
  return FALSE;
}

static void lin_wrapped(GString *o, Node *n, int depth) {
  if (simple(n)) lin(o, n, depth);
  else { g_string_append_c(o, '('); lin(o, n, depth); g_string_append_c(o, ')'); }
}

static void esc(GString *o, const char *s) {
  char *e = g_markup_escape_text(s, -1);
  g_string_append(o, e);
  g_free(e);
}

static void lin(GString *o, Node *n, int depth) {
  if (!n || depth > MAX_DEPTH || o->len > 20000) return;
  switch (n->kind) {
  case K_SYM:
    if (n->cls == C_BIN || n->cls == C_REL) { g_string_append(o, " "); esc(o, n->text); g_string_append(o, " "); }
    else esc(o, n->text);
    break;
  case K_TEXT: esc(o, n->text); if (n->cls == C_OP) g_string_append(o, " "); break;
  case K_LIST: for (guint i = 0; i < n->kids->len; i++) lin(o, n->kids->pdata[i], depth + 1); break;
  case K_FRAC: lin_wrapped(o, n->a, depth + 1); g_string_append(o, n->num ? "/" : ", "); lin_wrapped(o, n->b, depth + 1); break;
  case K_SQRT:
    if (n->b && n->b->kids && n->b->kids->len) { g_string_append(o, "<sup>"); lin(o, n->b, depth + 1); g_string_append(o, "</sup>"); }
    g_string_append(o, "√");
    lin_wrapped(o, n->a, depth + 1);
    break;
  case K_LEFTRIGHT:
    for (guint i = 0; i < n->kids->len; i++) {
      const char *d = n->delims->pdata[i];
      if (strcmp(d, ".")) esc(o, d);
      lin(o, n->kids->pdata[i], depth + 1);
    }
    if (n->delims->len > n->kids->len && strcmp(n->delims->pdata[n->kids->len], ".")) esc(o, n->delims->pdata[n->kids->len]);
    break;
  case K_BIGDELIM: if (strcmp(n->text, ".")) esc(o, n->text); break;
  case K_ACCENT: {
    lin(o, n->a, depth + 1);
    static const char *comb[] = {NULL, "⃗", "̄", "̅", "̲", "̂", "̃"};
    if (n->sub_kind == 0 && n->text) {
      const char *c = !strcmp(n->text, "ˆ") ? "̂" : !strcmp(n->text, "˜") ? "̃" : !strcmp(n->text, "˙") ? "̇"
                    : !strcmp(n->text, "¨") ? "̈" : !strcmp(n->text, "ˇ") ? "̌" : NULL;
      if (c && simple(n->a)) g_string_append(o, c);
    } else if (n->sub_kind < (int)G_N_ELEMENTS(comb) && comb[n->sub_kind] && simple(n->a)) g_string_append(o, comb[n->sub_kind]);
    break;
  }
  case K_SPACE: if (n->num > .1) g_string_append(o, n->num >= 1 ? " " : " "); break;
  case K_ARRAY:
    for (guint r = 0; r < n->kids->len; r++) {
      GPtrArray *row = n->kids->pdata[r];
      if (r) g_string_append(o, "; ");
      for (guint c = 0; c < row->len; c++) { if (c && n->sub_kind != A_ALIGN) g_string_append(o, ", "); lin(o, row->pdata[c], depth + 1); }
    }
    break;
  case K_BOX: case K_CANCEL: case K_SMASH: lin(o, n->a, depth + 1); break;
  case K_NOT: lin(o, n->a, depth + 1); g_string_append(o, "̸"); break;
  case K_OVERUNDER: lin(o, n->a, depth + 1); break;
  case K_XARROW: g_string_append(o, " → "); break;
  default: break;
  }
  if (n->sup) { g_string_append(o, "<sup>"); lin(o, n->sup, depth + 1); g_string_append(o, "</sup>"); }
  if (n->sub) { g_string_append(o, "<sub>"); lin(o, n->sub, depth + 1); g_string_append(o, "</sub>"); }
}

char *od_math_markup(const char *tex, int len) {
  if (len < 0) len = strlen(tex);
  Parser *P = parser_new(tex, len);
  Node *root = P->err ? NULL : parse_root(P);
  char *r;
  if (P->err || !root) {
    char *s = g_utf8_make_valid(tex, MIN(len, 2000));
    r = g_markup_escape_text(s, -1);
    g_free(s);
  } else {
    GString *o = g_string_new(NULL);
    lin(o, root, 0);
    r = g_string_free(o, FALSE);
  }
  parser_free(P);
  return r;
}

typedef struct {
  char *tex;
  int len;
  gboolean display;
  double px;
  guint32 ink;
  OdMath *m;
  int pad, width;
} View;

static void view_free(gpointer p) {
  View *v = p;
  od_math_free(v->m);
  g_free(v->tex);
  g_free(v);
}

static void view_measure(GtkWidget *w, View *v) {
  od_math_free(v->m);
  v->m = od_math_new(v->tex, v->len, v->display, v->px);
  double wd, a, d;
  od_math_extents(v->m, &wd, &a, &d);
  v->pad = v->display ? (int)ceil(v->px * .35) : 1;
  int h = (int)ceil(a) + (int)ceil(d) + 2 * v->pad;
  v->width = (int)ceil(wd) + 2;
  gtk_widget_set_size_request(w, v->width, h);
}

static gboolean view_draw(GtkWidget *w, cairo_t *cr, View *v) {
  double wd, a, d;
  od_math_extents(v->m, &wd, &a, &d);
  int aw = gtk_widget_get_allocated_width(w);
  double s = 1;
  GdkRGBA c = od_theme_rgba(v->ink);
  if (od_math_failed(v->m)) c.alpha *= .55;
  gdk_cairo_set_source_rgba(cr, &c);
  if (v->display) {
    if (wd > aw && wd > 0) s = MAX(.5, aw / wd);
    double x = (aw - wd * s) / 2;
    cairo_save(cr);
    cairo_translate(cr, MAX(0, x), v->pad + ceil(a) * s);
    cairo_scale(cr, s, s);
    od_math_draw(v->m, cr, 0, 0);
    cairo_restore(cr);
  } else od_math_draw(v->m, cr, 1, v->pad + ceil(a));
  return FALSE;
}

GtkWidget *od_math_view_new(const char *tex, int len, gboolean display, double px, guint32 ink) {
  GtkWidget *w = gtk_drawing_area_new();
  View *v = g_new0(View, 1);
  if (len < 0) len = strlen(tex);
  v->tex = g_strndup(tex, len);
  v->len = len;
  v->display = display;
  v->px = px;
  v->ink = ink;
  g_object_set_data_full(G_OBJECT(w), "od-math", v, view_free);
  g_signal_connect(w, "draw", G_CALLBACK(view_draw), v);
  view_measure(w, v);
  if (od_math_failed(v->m)) {
    char *tip = g_strndup(tex, MIN(len, 300));
    gtk_widget_set_tooltip_text(w, tip);
    g_free(tip);
  }
  return w;
}

void od_math_view_set_px(GtkWidget *w, double px) {
  View *v = g_object_get_data(G_OBJECT(w), "od-math");
  if (!v || fabs(v->px - px) < .01) return;
  v->px = px;
  view_measure(w, v);
  gtk_widget_queue_resize(w);
}

int od_math_view_descent(GtkWidget *w) {
  View *v = g_object_get_data(G_OBJECT(w), "od-math");
  if (!v) return 0;
  double d;
  od_math_extents(v->m, NULL, NULL, &d);
  return (int)ceil(d) + v->pad;
}

gboolean od_math_view_failed(GtkWidget *w) {
  View *v = g_object_get_data(G_OBJECT(w), "od-math");
  return v && od_math_failed(v->m);
}

int od_math_view_width(GtkWidget *w) {
  View *v = g_object_get_data(G_OBJECT(w), "od-math");
  return v ? v->width : 0;
}
