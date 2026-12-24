/*
 * YAML support shared with Std::Yaml.
 *
 * Included by std_runtime.c after the JSON node helpers, so YAML values use the
 * same opaque handles as JSON values. Supports the YAML subset used by
 * Rails-style configuration files: block mappings/sequences, flow collections,
 * scalar types, quoted strings, anchors, aliases, merge keys, comments, and
 * literal/folded block scalars.
 */

typedef struct YamlLine {
    const char *raw;
    int raw_len;
    const char *text;
    int len;
    int indent;
    int blank;
    int line_no;
} YamlLine;

typedef struct YamlAnchor {
    const char *name;
    int len;
    JsonNode *node;
} YamlAnchor;

typedef struct YamlParser {
    const char *data;
    int64_t len;
    YamlLine *lines;
    int count;
    int pos;
    YamlAnchor *anchors;
    int anchor_count;
    int anchor_cap;
    int depth;
    char err[256];
} YamlParser;

typedef struct YamlBuf {
    char *data;
    size_t len;
    size_t cap;
} YamlBuf;

static void yaml_buf_write(YamlBuf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 128;
        while (cap < b->len + n + 1) cap *= 2;
        char *next = (char *)realloc(b->data, cap);
        if (next == NULL) std_panicf("Std::Yaml: out of memory");
        b->data = next;
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void yaml_buf_putc(YamlBuf *b, char c) {
    yaml_buf_write(b, &c, 1);
}

static void yaml_buf_puts(YamlBuf *b, const char *s) {
    yaml_buf_write(b, s, strlen(s));
}

static void yaml_buf_reset(YamlBuf *b) {
    b->len = 0;
    if (b->data != NULL) b->data[0] = '\0';
}

static void yaml_error(YamlParser *p, int line_no, const char *msg) {
    if (p->err[0] != '\0') return;
    snprintf(p->err, sizeof(p->err), "YAML error at line %d: %s", line_no, msg);
}

static int yaml_is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int yaml_is_blank_char(char c) {
    return c == ' ' || c == '\t' || c == '\r';
}

static int yaml_is_quote(char c) {
    return c == '"' || c == '\'';
}

static int yaml_name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-';
}

static void yaml_trim_range(const char *s, int *len_out, int *start_out) {
    int start = 0;
    int len = *len_out;
    while (start < len && yaml_is_blank_char(s[start])) start++;
    while (len > start && yaml_is_blank_char(s[len - 1])) len--;
    *start_out = start;
    *len_out = len - start;
}

static void yaml_clean_line(const char *raw, int raw_len, const char **text_out, int *len_out) {
    int i = 0;
    while (i < raw_len && raw[i] == ' ') i++;
    int start = i;
    int len = raw_len;
    char quote = 0;
    int escaped = 0;
    while (i < raw_len) {
        char c = raw[i];
        if (quote == '"') {
            if (escaped) escaped = 0;
            else if (c == '\\') escaped = 1;
            else if (c == '"') quote = 0;
            i++;
            continue;
        }
        if (quote == '\'') {
            if (c == '\'') {
                if (i + 1 < raw_len && raw[i + 1] == '\'') {
                    i += 2;
                    continue;
                }
                quote = 0;
            }
            i++;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            i++;
            continue;
        }
        if (c == '#' && (i == start || yaml_is_ws(raw[i - 1]))) {
            len = i;
            break;
        }
        i++;
    }
    while (len > start && yaml_is_blank_char(raw[len - 1])) len--;
    *text_out = raw + start;
    *len_out = len - start;
}

static int yaml_is_seq_content(const char *s, int len) {
    return len > 0 && s[0] == '-' && (len == 1 || s[1] == ' ' || s[1] == '\t');
}

static void yaml_skip_blank(YamlParser *p) {
    while (p->pos < p->count && p->lines[p->pos].blank) p->pos++;
}

static void *yaml_str_copy(const char *s, int len) {
    return stone_str_new(s, len);
}

static int yaml_find_key_sep(const char *s, int len) {
    if (len <= 0) return -1;
    int i = 0;
    if (yaml_is_quote(s[0])) {
        char q = s[0];
        i = 1;
        int escaped = 0;
        while (i < len) {
            char c = s[i];
            if (q == '"' && escaped) {
                escaped = 0;
                i++;
                continue;
            }
            if (q == '"' && c == '\\') {
                escaped = 1;
                i++;
                continue;
            }
            if (q == '\'' && c == '\'' && i + 1 < len && s[i + 1] == '\'') {
                i += 2;
                continue;
            }
            if (c == q) {
                i++;
                while (i < len && yaml_is_blank_char(s[i])) i++;
                if (i < len && s[i] == ':' &&
                    (i + 1 == len || yaml_is_ws(s[i + 1]))) {
                    return i;
                }
                return -1;
            }
            i++;
        }
        return -1;
    }
    int flow_depth = 0;
    for (i = 0; i < len; i++) {
        char c = s[i];
        if (c == '[' || c == '{') flow_depth++;
        else if (c == ']' || c == '}') {
            if (flow_depth > 0) flow_depth--;
        }
        if (c == ':' && flow_depth == 0 &&
            (i + 1 == len || yaml_is_ws(s[i + 1]))) {
            return i;
        }
    }
    return -1;
}

static int yaml_hex(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void yaml_append_utf8(YamlBuf *b, uint32_t cp) {
    char tmp[4];
    size_t n = 0;
    if (cp <= 0x7F) {
        tmp[n++] = (char)cp;
    } else if (cp <= 0x7FF) {
        tmp[n++] = (char)(0xC0 | (cp >> 6));
        tmp[n++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0xFFFF) {
        tmp[n++] = (char)(0xE0 | (cp >> 12));
        tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[n++] = (char)(0x80 | (cp & 0x3F));
    } else {
        tmp[n++] = (char)(0xF0 | (cp >> 18));
        tmp[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[n++] = (char)(0x80 | (cp & 0x3F));
    }
    yaml_buf_write(b, tmp, n);
}

static int yaml_parse_quoted_buffer(const char *s, int len, int *consumed, YamlBuf *out) {
    if (len <= 0 || !yaml_is_quote(s[0])) return 0;
    char q = s[0];
    int i = 1;
    yaml_buf_reset(out);
    while (i < len) {
        char c = s[i++];
        if (q == '\'') {
            if (c == '\'') {
                if (i < len && s[i] == '\'') {
                    yaml_buf_putc(out, '\'');
                    i++;
                    continue;
                }
                *consumed = i;
                return 1;
            }
            yaml_buf_putc(out, c);
            continue;
        }
        if (c == '"') {
            *consumed = i;
            return 1;
        }
        if (c != '\\') {
            yaml_buf_putc(out, c);
            continue;
        }
        if (i >= len) return -1;
        char esc = s[i++];
        switch (esc) {
            case '0': yaml_buf_putc(out, '\0'); break;
            case 'a': yaml_buf_putc(out, '\a'); break;
            case 'b': yaml_buf_putc(out, '\b'); break;
            case 't': case '\t': yaml_buf_putc(out, '\t'); break;
            case 'n': yaml_buf_putc(out, '\n'); break;
            case 'v': yaml_buf_putc(out, '\v'); break;
            case 'f': yaml_buf_putc(out, '\f'); break;
            case 'r': yaml_buf_putc(out, '\r'); break;
            case 'e': yaml_buf_putc(out, 0x1B); break;
            case ' ': yaml_buf_putc(out, ' '); break;
            case '"': yaml_buf_putc(out, '"'); break;
            case '/': yaml_buf_putc(out, '/'); break;
            case '\\': yaml_buf_putc(out, '\\'); break;
            case 'x': case 'u': case 'U': {
                int digits = esc == 'x' ? 2 : (esc == 'u' ? 4 : 8);
                if (i + digits > len) return -1;
                uint32_t cp = 0;
                for (int k = 0; k < digits; k++) {
                    int h = yaml_hex(s[i + k]);
                    if (h < 0) return -1;
                    cp = (cp << 4) | (uint32_t)h;
                }
                i += digits;
                yaml_append_utf8(out, cp);
                break;
            }
            case '\n':
                while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
                break;
            default:
                return -1;
        }
    }
    return -1;
}

static int yaml_text_equal_ci(const char *s, int len, const char *lit) {
    int n = (int)strlen(lit);
    if (len != n) return 0;
    for (int i = 0; i < len; i++) {
        char a = s[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a != lit[i]) return 0;
    }
    return 1;
}

static JsonNode *yaml_node_string(const char *s, int len) {
    JsonNode *n = json_node(JSON_STRING);
    n->sval = yaml_str_copy(s, len);
    return n;
}

static int yaml_is_int_text(const char *s, int len, int64_t *value_out) {
    if (len <= 0) return 0;
    int i = 0;
    int neg = 0;
    if (s[i] == '+' || s[i] == '-') {
        neg = s[i] == '-';
        i++;
    }
    if (i >= len) return 0;
    int base = 10;
    if (i + 1 < len && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
        base = 16;
        i += 2;
    } else if (i + 1 < len && s[i] == '0' && (s[i + 1] == 'o' || s[i + 1] == 'O')) {
        base = 8;
        i += 2;
    } else if (i + 1 < len && s[i] == '0' && (s[i + 1] == 'b' || s[i + 1] == 'B')) {
        base = 2;
        i += 2;
    }
    int digits = 0;
    uint64_t acc = 0;
    int overflow = 0;
    for (; i < len; i++) {
        char c = s[i];
        if (c == '_') continue;
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return 0;
        if (d >= base) return 0;
        digits++;
        if (acc > (UINT64_MAX - (uint64_t)d) / (uint64_t)base) overflow = 1;
        else acc = acc * (uint64_t)base + (uint64_t)d;
    }
    if (digits == 0 || overflow) return 0;
    int64_t v = (int64_t)acc;
    if (neg) {
        if (acc > (uint64_t)INT64_MAX + 1u) return 0;
        v = -(int64_t)acc;
    } else if (acc > (uint64_t)INT64_MAX) {
        return 0;
    }
    *value_out = v;
    return 1;
}

static int yaml_is_float_text(const char *s, int len, double *value_out) {
    if (len <= 0) return 0;
    if (yaml_text_equal_ci(s, len, ".inf") || yaml_text_equal_ci(s, len, "+.inf")) {
        *value_out = INFINITY;
        return 1;
    }
    if (yaml_text_equal_ci(s, len, "-.inf")) {
        *value_out = -INFINITY;
        return 1;
    }
    if (yaml_text_equal_ci(s, len, ".nan")) {
        *value_out = NAN;
        return 1;
    }
    int i = 0;
    if (s[i] == '+' || s[i] == '-') i++;
    int digits = 0;
    int dots = 0;
    for (; i < len; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') { digits++; continue; }
        if (c == '_') continue;
        if (c == '.') { dots++; continue; }
        break;
    }
    if (digits == 0 || dots != 1) return 0;
    if (i < len && (s[i] == 'e' || s[i] == 'E')) {
        i++;
        if (i < len && (s[i] == '+' || s[i] == '-')) i++;
        int exp_digits = 0;
        while (i < len) {
            if (s[i] >= '0' && s[i] <= '9') exp_digits++;
            else if (s[i] != '_') return 0;
            i++;
        }
        if (exp_digits == 0) return 0;
    }
    if (i != len) return 0;
    YamlBuf clean;
    memset(&clean, 0, sizeof(clean));
    for (int k = 0; k < len; k++) {
        if (s[k] != '_') yaml_buf_putc(&clean, s[k]);
    }
    char *end = NULL;
    errno = 0;
    double v = strtod(clean.data, &end);
    int ok = end == clean.data + clean.len && errno != ERANGE;
    free(clean.data);
    if (!ok) return 0;
    *value_out = v;
    return 1;
}

static JsonNode *yaml_parse_scalar_text(YamlParser *p, const char *s, int len, int line_no, int force_string) {
    int start = 0;
    int n = len;
    yaml_trim_range(s, &n, &start);
    s += start;
    len = n;
    if (len == 0) return &g_json_null_node;
    if (!force_string && s[0] == '!' && len >= 2 && s[1] == '!') {
        int i = 2;
        while (i < len && s[i] != ' ' && s[i] != '\t') i++;
        int tag_str = (i == 5 && memcmp(s, "!!str", 5) == 0);
        while (i < len && yaml_is_blank_char(s[i])) i++;
        return yaml_parse_scalar_text(p, s + i, len - i, line_no, tag_str ? 1 : 0);
    }
    if (yaml_is_quote(s[0])) {
        YamlBuf out;
        memset(&out, 0, sizeof(out));
        int consumed = 0;
        int rc = yaml_parse_quoted_buffer(s, len, &consumed, &out);
        if (rc <= 0) {
            free(out.data);
            yaml_error(p, line_no, "invalid quoted string");
            return NULL;
        }
        int tail_start = 0;
        int tail = len - consumed;
        const char *tail_s = s + consumed;
        yaml_trim_range(tail_s, &tail, &tail_start);
        if (tail != 0) {
            free(out.data);
            yaml_error(p, line_no, "unexpected text after quoted string");
            return NULL;
        }
        JsonNode *node = yaml_node_string(out.data ? out.data : "", (int)out.len);
        free(out.data);
        return node;
    }
    if (!force_string) {
        if (yaml_text_equal_ci(s, len, "null") || (len == 1 && s[0] == '~')) {
            return &g_json_null_node;
        }
        if (yaml_text_equal_ci(s, len, "true") || yaml_text_equal_ci(s, len, "yes") ||
            yaml_text_equal_ci(s, len, "on")) {
            return &g_json_bool_true;
        }
        if (yaml_text_equal_ci(s, len, "false") || yaml_text_equal_ci(s, len, "no") ||
            yaml_text_equal_ci(s, len, "off")) {
            return &g_json_bool_false;
        }
        int64_t iv = 0;
        if (yaml_is_int_text(s, len, &iv)) {
            JsonNode *node = json_node(JSON_INT);
            node->ival = iv;
            return node;
        }
        double fv = 0.0;
        if (yaml_is_float_text(s, len, &fv)) {
            JsonNode *node = json_node(JSON_FLOAT);
            node->fval = fv;
            return node;
        }
    }
    return yaml_node_string(s, len);
}

static JsonNode *yaml_anchor_find(YamlParser *p, const char *name, int len) {
    for (int i = p->anchor_count - 1; i >= 0; i--) {
        if (p->anchors[i].len == len &&
            memcmp(p->anchors[i].name, name, (size_t)len) == 0) {
            return p->anchors[i].node;
        }
    }
    return NULL;
}

static void yaml_anchor_add(YamlParser *p, const char *name, int len, JsonNode *node) {
    if (p->anchor_count >= p->anchor_cap) {
        int cap = p->anchor_cap ? p->anchor_cap * 2 : 8;
        YamlAnchor *next = (YamlAnchor *)realloc(p->anchors, sizeof(YamlAnchor) * (size_t)cap);
        if (next == NULL) std_panicf("Std::Yaml: out of memory");
        p->anchors = next;
        p->anchor_cap = cap;
    }
    p->anchors[p->anchor_count].name = name;
    p->anchors[p->anchor_count].len = len;
    p->anchors[p->anchor_count].node = node;
    p->anchor_count++;
}

static JsonNode *yaml_parse_flow_value(YamlParser *p, const char *s, int len, int *pos, int line_no);

static int yaml_parse_flow_key(YamlParser *p, const char *s, int len, int *pos, int line_no, void **key_out) {
    int i = *pos;
    while (i < len && yaml_is_ws(s[i])) i++;
    if (i >= len) {
        yaml_error(p, line_no, "expected flow key");
        return 0;
    }
    if (yaml_is_quote(s[i])) {
        YamlBuf out;
        memset(&out, 0, sizeof(out));
        int consumed = 0;
        int rc = yaml_parse_quoted_buffer(s + i, len - i, &consumed, &out);
        if (rc <= 0) {
            free(out.data);
            yaml_error(p, line_no, "invalid quoted flow key");
            return 0;
        }
        *key_out = yaml_str_copy(out.data ? out.data : "", (int)out.len);
        free(out.data);
        i += consumed;
    } else {
        int start = i;
        while (i < len && s[i] != ':' && s[i] != ',' && s[i] != '}' && s[i] != ']') i++;
        int klen = i - start;
        int trim_start = 0;
        const char *ks = s + start;
        yaml_trim_range(ks, &klen, &trim_start);
        *key_out = yaml_str_copy(ks + trim_start, klen);
    }
    while (i < len && yaml_is_ws(s[i])) i++;
    if (i >= len || s[i] != ':') {
        yaml_error(p, line_no, "expected ':' in flow mapping");
        return 0;
    }
    *pos = i + 1;
    return 1;
}

static JsonNode *yaml_parse_flow_value(YamlParser *p, const char *s, int len, int *pos, int line_no) {
    int i = *pos;
    while (i < len && yaml_is_ws(s[i])) i++;
    if (i >= len) {
        yaml_error(p, line_no, "unexpected end of flow value");
        return NULL;
    }
    if (p->depth > 128) {
        yaml_error(p, line_no, "nesting too deep");
        return NULL;
    }
    char c = s[i];
    if (c == '[') {
        i++;
        JsonNode *arr = json_array_node_new(0);
        while (i < len && yaml_is_ws(s[i])) i++;
        if (i < len && s[i] == ']') {
            *pos = i + 1;
            return arr;
        }
        for (;;) {
            while (i < len && yaml_is_ws(s[i])) i++;
            *pos = i;
            p->depth++;
            JsonNode *item = yaml_parse_flow_value(p, s, len, pos, line_no);
            p->depth--;
            if (item == NULL) return NULL;
            if (!json_array_grow(arr)) {
                yaml_error(p, line_no, "out of memory");
                return NULL;
            }
            arr->items[arr->count++] = item;
            i = *pos;
            while (i < len && yaml_is_ws(s[i])) i++;
            if (i >= len) {
                yaml_error(p, line_no, "unterminated flow sequence");
                return NULL;
            }
            if (s[i] == ']') {
                *pos = i + 1;
                return arr;
            }
            if (s[i] != ',') {
                yaml_error(p, line_no, "expected ',' or ']' in flow sequence");
                return NULL;
            }
            i++;
        }
    }
    if (c == '{') {
        i++;
        JsonNode *obj = json_object_node_new(0);
        while (i < len && yaml_is_ws(s[i])) i++;
        if (i < len && s[i] == '}') {
            *pos = i + 1;
            return obj;
        }
        for (;;) {
            *pos = i;
            void *key = NULL;
            if (!yaml_parse_flow_key(p, s, len, pos, line_no, &key)) return NULL;
            i = *pos;
            while (i < len && yaml_is_ws(s[i])) i++;
            *pos = i;
            p->depth++;
            JsonNode *val = yaml_parse_flow_value(p, s, len, pos, line_no);
            p->depth--;
            if (val == NULL) return NULL;
            if (!json_object_grow(obj)) {
                yaml_error(p, line_no, "out of memory");
                return NULL;
            }
            obj->keys[obj->count] = key;
            obj->items[obj->count] = val;
            obj->count++;
            i = *pos;
            while (i < len && yaml_is_ws(s[i])) i++;
            if (i >= len) {
                yaml_error(p, line_no, "unterminated flow mapping");
                return NULL;
            }
            if (s[i] == '}') {
                *pos = i + 1;
                return obj;
            }
            if (s[i] != ',') {
                yaml_error(p, line_no, "expected ',' or '}' in flow mapping");
                return NULL;
            }
            i++;
        }
    }
    if (c == '*') {
        int start = ++i;
        while (i < len && yaml_name_char(s[i])) i++;
        int nlen = i - start;
        JsonNode *node = yaml_anchor_find(p, s + start, nlen);
        if (node == NULL) {
            yaml_error(p, line_no, "unknown YAML alias");
            return NULL;
        }
        *pos = i;
        return node;
    }
    if (c == '&') {
        int start = ++i;
        while (i < len && yaml_name_char(s[i])) i++;
        int nlen = i - start;
        while (i < len && yaml_is_ws(s[i])) i++;
        *pos = i;
        p->depth++;
        JsonNode *node = yaml_parse_flow_value(p, s, len, pos, line_no);
        p->depth--;
        if (node == NULL) return NULL;
        yaml_anchor_add(p, s + start, nlen, node);
        return node;
    }
    if (yaml_is_quote(c)) {
        YamlBuf out;
        memset(&out, 0, sizeof(out));
        int consumed = 0;
        int rc = yaml_parse_quoted_buffer(s + i, len - i, &consumed, &out);
        if (rc <= 0) {
            free(out.data);
            yaml_error(p, line_no, "invalid quoted string");
            return NULL;
        }
        JsonNode *node = yaml_node_string(out.data ? out.data : "", (int)out.len);
        free(out.data);
        *pos = i + consumed;
        return node;
    }
    int start = i;
    int depth = 0;
    while (i < len) {
        char ch = s[i];
        if (ch == '[' || ch == '{') depth++;
        else if (ch == ']' || ch == '}') {
            if (depth == 0) break;
            depth--;
        }
        if (depth == 0 && (ch == ',' || ch == ']' || ch == '}')) break;
        i++;
    }
    int slen = i - start;
    *pos = i;
    return yaml_parse_scalar_text(p, s + start, slen, line_no, 0);
}

static void yaml_merge_object(YamlParser *p, JsonNode *obj, JsonNode *src, int line_no) {
    if (src == NULL) return;
    if (src->kind == JSON_ARRAY) {
        for (int i = 0; i < src->count; i++) {
            yaml_merge_object(p, obj, src->items[i], line_no);
        }
        return;
    }
    if (src->kind != JSON_OBJECT) {
        yaml_error(p, line_no, "merge key value must be a mapping or sequence of mappings");
        return;
    }
    if (obj == src) return;
    for (int i = 0; i < src->count; i++) {
        JsonNode *existing = json_find_key(obj, src->keys[i]);
        if (existing != NULL) continue;
        if (!json_object_grow(obj)) {
            yaml_error(p, line_no, "out of memory");
            return;
        }
        obj->keys[obj->count] = src->keys[i];
        obj->items[obj->count] = src->items[i];
        obj->count++;
    }
}

static void yaml_object_put(YamlParser *p, JsonNode *obj, void *key, JsonNode *val, int line_no) {
    StoneString *ks = (StoneString *)key;
    if (ks != NULL && ks->len == 2 && ks->data != NULL && ks->data[0] == '<' && ks->data[1] == '<') {
        yaml_merge_object(p, obj, val, line_no);
        return;
    }
    stone_json_object_set(json_to_handle(obj), key, json_to_handle(val));
}

static int yaml_raw_blank(const YamlLine *line) {
    for (int i = 0; i < line->raw_len; i++) {
        char c = line->raw[i];
        if (c != ' ' && c != '\t' && c != '\r') return 0;
    }
    return 1;
}

static void yaml_chomp(YamlBuf *b, int chomp) {
    if (b->len == 0 || chomp == 1) return;
    if (chomp == -1) {
        while (b->len > 0 && b->data[b->len - 1] == '\n') b->len--;
    } else {
        while (b->len > 1 && b->data[b->len - 1] == '\n' && b->data[b->len - 2] == '\n') b->len--;
    }
    b->data[b->len] = '\0';
}

static JsonNode *yaml_parse_block_scalar(YamlParser *p, const char *rest, int rest_len, int parent_indent, int line_no) {
    int folded = rest[0] == '>';
    int chomp = 0;
    int explicit_indent = 0;
    for (int i = 1; i < rest_len; i++) {
        char c = rest[i];
        if (c == '-') chomp = -1;
        else if (c == '+') chomp = 1;
        else if (c >= '1' && c <= '9' && explicit_indent == 0) explicit_indent = c - '0';
        else if (c == ' ' || c == '\t') continue;
        else {
            yaml_error(p, line_no, "invalid block scalar header");
            return NULL;
        }
    }
    int start_pos = p->pos;
    int base_indent = explicit_indent > 0 ? parent_indent + explicit_indent : -1;
    int end = start_pos;
    while (end < p->count) {
        YamlLine *line = &p->lines[end];
        if (yaml_raw_blank(line)) {
            end++;
            continue;
        }
        if (line->indent <= parent_indent) break;
        if (base_indent < 0) base_indent = line->indent;
        if (line->indent < base_indent) {
            yaml_error(p, line->line_no, "invalid block scalar indentation");
            return NULL;
        }
        end++;
    }
    if (base_indent < 0) base_indent = parent_indent + 1;
    YamlBuf out;
    memset(&out, 0, sizeof(out));
    int prev_blank = 1;
    int any = 0;
    for (int i = start_pos; i < end; i++) {
        YamlLine *line = &p->lines[i];
        int blank = yaml_raw_blank(line);
        if (blank) {
            if (folded) yaml_buf_putc(&out, '\n');
            else yaml_buf_putc(&out, '\n');
            prev_blank = 1;
            continue;
        }
        int start = base_indent;
        if (start > line->raw_len) start = line->raw_len;
        const char *content = line->raw + start;
        int clen = line->raw_len - start;
        if (folded) {
            if (any && !prev_blank) yaml_buf_putc(&out, ' ');
            yaml_buf_write(&out, content, (size_t)clen);
            prev_blank = 0;
        } else {
            yaml_buf_write(&out, content, (size_t)clen);
            yaml_buf_putc(&out, '\n');
        }
        any = 1;
    }
    if (folded && any && !prev_blank) yaml_buf_putc(&out, '\n');
    yaml_chomp(&out, chomp);
    JsonNode *node = yaml_node_string(out.data ? out.data : "", (int)out.len);
    free(out.data);
    p->pos = end;
    return node;
}

static JsonNode *yaml_parse_block(YamlParser *p, int line_no);

static JsonNode *yaml_parse_value_after(YamlParser *p, const char *rest, int rest_len,
    int parent_indent, int allow_indentless_seq, int line_no) {
    int start = 0;
    int n = rest_len;
    yaml_trim_range(rest, &n, &start);
    rest += start;
    rest_len = n;
    const char *anchor_name = NULL;
    int anchor_len = 0;
    if (rest_len > 0 && rest[0] == '&') {
        int i = 1;
        while (i < rest_len && yaml_name_char(rest[i])) i++;
        anchor_name = rest + 1;
        anchor_len = i - 1;
        while (i < rest_len && yaml_is_blank_char(rest[i])) i++;
        rest += i;
        rest_len -= i;
    }
    if (rest_len > 0 && rest[0] == '*') {
        int i = 1;
        while (i < rest_len && yaml_name_char(rest[i])) i++;
        JsonNode *node = yaml_anchor_find(p, rest + 1, i - 1);
        if (node == NULL) {
            yaml_error(p, line_no, "unknown YAML alias");
            return NULL;
        }
        if (anchor_name != NULL) yaml_anchor_add(p, anchor_name, anchor_len, node);
        return node;
    }
    JsonNode *node = NULL;
    if (rest_len == 0) {
        int save = p->pos;
        yaml_skip_blank(p);
        int nested = 0;
        if (p->pos < p->count) {
            YamlLine *next = &p->lines[p->pos];
            if (next->indent > parent_indent) nested = 1;
            else if (allow_indentless_seq && next->indent == parent_indent &&
                     yaml_is_seq_content(next->text, next->len)) nested = 1;
        }
        if (nested) {
            node = yaml_parse_block(p, line_no);
        } else {
            p->pos = save;
            node = &g_json_null_node;
        }
    } else if (rest[0] == '|' || rest[0] == '>') {
        node = yaml_parse_block_scalar(p, rest, rest_len, parent_indent, line_no);
    } else if (rest[0] == '[' || rest[0] == '{') {
        int fpos = 0;
        p->depth++;
        node = yaml_parse_flow_value(p, rest, rest_len, &fpos, line_no);
        p->depth--;
        if (node != NULL) {
            while (fpos < rest_len && yaml_is_ws(rest[fpos])) fpos++;
            if (fpos != rest_len) {
                yaml_error(p, line_no, "unexpected text after flow value");
                return NULL;
            }
        }
    } else {
        node = yaml_parse_scalar_text(p, rest, rest_len, line_no, 0);
    }
    if (node != NULL && anchor_name != NULL) {
        yaml_anchor_add(p, anchor_name, anchor_len, node);
    }
    return node;
}

static void *yaml_parse_key_text(YamlParser *p, const char *s, int len, int line_no) {
    int start = 0;
    int n = len;
    yaml_trim_range(s, &n, &start);
    s += start;
    len = n;
    if (len <= 0) {
        yaml_error(p, line_no, "empty mapping key");
        return NULL;
    }
    if (yaml_is_quote(s[0])) {
        YamlBuf out;
        memset(&out, 0, sizeof(out));
        int consumed = 0;
        int rc = yaml_parse_quoted_buffer(s, len, &consumed, &out);
        if (rc <= 0) {
            free(out.data);
            yaml_error(p, line_no, "invalid quoted mapping key");
            return NULL;
        }
        void *key = yaml_str_copy(out.data ? out.data : "", (int)out.len);
        free(out.data);
        return key;
    }
    return yaml_str_copy(s, len);
}

static int yaml_parse_mapping_entries(YamlParser *p, int indent, JsonNode *obj) {
    for (;;) {
        yaml_skip_blank(p);
        if (p->pos >= p->count) break;
        YamlLine *line = &p->lines[p->pos];
        if (line->indent < indent) break;
        if (line->indent > indent) {
            yaml_error(p, line->line_no, "unexpected indentation in mapping");
            return 0;
        }
        if (yaml_is_seq_content(line->text, line->len)) break;
        int sep = yaml_find_key_sep(line->text, line->len);
        if (sep < 0) {
            yaml_error(p, line->line_no, "expected mapping key");
            return 0;
        }
        void *key = yaml_parse_key_text(p, line->text, sep, line->line_no);
        if (key == NULL) return 0;
        const char *rest = line->text + sep + 1;
        int rest_len = line->len - sep - 1;
        int lno = line->line_no;
        p->pos++;
        JsonNode *val = yaml_parse_value_after(p, rest, rest_len, indent, 1, lno);
        if (val == NULL) return 0;
        yaml_object_put(p, obj, key, val, lno);
        if (p->err[0] != '\0') return 0;
    }
    return 1;
}

static JsonNode *yaml_parse_mapping(YamlParser *p, int indent) {
    JsonNode *obj = json_object_node_new(0);
    if (!yaml_parse_mapping_entries(p, indent, obj)) return NULL;
    return obj;
}

static JsonNode *yaml_parse_sequence(YamlParser *p, int indent) {
    JsonNode *arr = json_array_node_new(0);
    for (;;) {
        yaml_skip_blank(p);
        if (p->pos >= p->count) break;
        YamlLine *line = &p->lines[p->pos];
        if (line->indent < indent) break;
        if (line->indent > indent) {
            yaml_error(p, line->line_no, "unexpected indentation in sequence");
            return NULL;
        }
        if (!yaml_is_seq_content(line->text, line->len)) break;
        int lno = line->line_no;
        int off = 1;
        while (off < line->len && yaml_is_blank_char(line->text[off])) off++;
        int item_indent = indent + off;
        const char *rest = line->text + off;
        int rest_len = line->len - off;
        p->pos++;
        const char *anchor_name = NULL;
        int anchor_len = 0;
        int rs = 0;
        int rl = rest_len;
        yaml_trim_range(rest, &rl, &rs);
        rest += rs;
        rest_len = rl;
        if (rest_len > 0 && rest[0] == '&') {
            int j = 1;
            while (j < rest_len && yaml_name_char(rest[j])) j++;
            anchor_name = rest + 1;
            anchor_len = j - 1;
            while (j < rest_len && yaml_is_blank_char(rest[j])) j++;
            rest += j;
            rest_len -= j;
        }
        JsonNode *node = NULL;
        if (rest_len == 0) {
            node = yaml_parse_value_after(p, "", 0, indent, 0, lno);
        } else if (rest[0] == '*' || rest[0] == '|' || rest[0] == '>' ||
                   rest[0] == '[' || rest[0] == '{') {
            if (rest[0] == '|' || rest[0] == '>') {
                node = yaml_parse_block_scalar(p, rest, rest_len, indent, lno);
            } else {
                node = yaml_parse_value_after(p, rest, rest_len, item_indent, 0, lno);
            }
        } else {
            int sep = yaml_find_key_sep(rest, rest_len);
            if (sep >= 0) {
                JsonNode *obj = json_object_node_new(0);
                void *key = yaml_parse_key_text(p, rest, sep, lno);
                if (key == NULL) return NULL;
                const char *vrest = rest + sep + 1;
                int vlen = rest_len - sep - 1;
                JsonNode *val = yaml_parse_value_after(p, vrest, vlen, item_indent, 1, lno);
                if (val == NULL) return NULL;
                yaml_object_put(p, obj, key, val, lno);
                if (p->err[0] != '\0') return NULL;
                if (!yaml_parse_mapping_entries(p, item_indent, obj)) return NULL;
                node = obj;
            } else {
                node = yaml_parse_scalar_text(p, rest, rest_len, lno, 0);
            }
        }
        if (node == NULL) return NULL;
        if (anchor_name != NULL) yaml_anchor_add(p, anchor_name, anchor_len, node);
        if (!json_array_grow(arr)) {
            yaml_error(p, lno, "out of memory");
            return NULL;
        }
        arr->items[arr->count++] = node;
    }
    return arr;
}

static JsonNode *yaml_parse_block(YamlParser *p, int line_no) {
    (void)line_no;
    yaml_skip_blank(p);
    if (p->pos >= p->count) return &g_json_null_node;
    YamlLine *line = &p->lines[p->pos];
    int indent = line->indent;
    if (yaml_is_seq_content(line->text, line->len)) {
        return yaml_parse_sequence(p, indent);
    }
    if (yaml_find_key_sep(line->text, line->len) >= 0) {
        return yaml_parse_mapping(p, indent);
    }
    int lno = line->line_no;
    const char *text = line->text;
    int len = line->len;
    p->pos++;
    return yaml_parse_value_after(p, text, len, indent, 0, lno);
}

static int yaml_build_lines(YamlParser *p, char *err, size_t errsz) {
    int cap = 16;
    p->lines = (YamlLine *)malloc(sizeof(YamlLine) * (size_t)cap);
    if (p->lines == NULL) std_panicf("Std::Yaml: out of memory");
    int64_t pos = 0;
    int line_no = 1;
    while (pos <= p->len) {
        int64_t start = pos;
        while (pos < p->len && p->data[pos] != '\n') pos++;
        int64_t end = pos;
        if (end > start && p->data[end - 1] == '\r') end--;
        if (p->count >= cap) {
            cap *= 2;
            YamlLine *next = (YamlLine *)realloc(p->lines, sizeof(YamlLine) * (size_t)cap);
            if (next == NULL) std_panicf("Std::Yaml: out of memory");
            p->lines = next;
        }
        YamlLine *line = &p->lines[p->count++];
        line->raw = p->data + start;
        line->raw_len = (int)(end - start);
        line->line_no = line_no;
        int indent = 0;
        while (indent < line->raw_len && line->raw[indent] == ' ') indent++;
        if (indent < line->raw_len && line->raw[indent] == '\t') {
            snprintf(err, errsz, "YAML error at line %d: tab indentation is not supported", line_no);
            return 0;
        }
        line->indent = indent;
        yaml_clean_line(line->raw, line->raw_len, &line->text, &line->len);
        line->blank = line->len == 0;
        line_no++;
        if (pos >= p->len) break;
        pos++;
    }
    return 1;
}

static void *yaml_parse_result(const char *data, int64_t len) {
    YamlParser p;
    memset(&p, 0, sizeof(p));
    p.data = data;
    p.len = len;
    char err[256];
    err[0] = '\0';
    if (!yaml_build_lines(&p, err, sizeof(err))) {
        free(p.lines);
        return res_err_c(err);
    }
    JsonNode *root = NULL;
    yaml_skip_blank(&p);
    while (p.pos < p.count && p.lines[p.pos].indent == 0 &&
           p.lines[p.pos].len > 0 && p.lines[p.pos].text[0] == '%') {
        p.pos++;
        yaml_skip_blank(&p);
    }
    if (p.pos < p.count && p.lines[p.pos].indent == 0 && p.lines[p.pos].len == 3 &&
        (memcmp(p.lines[p.pos].text, "---", 3) == 0 ||
         memcmp(p.lines[p.pos].text, "...", 3) == 0)) {
        p.pos++;
        yaml_skip_blank(&p);
    }
    if (p.pos >= p.count) {
        root = &g_json_null_node;
    } else {
        root = yaml_parse_block(&p, p.lines[p.pos].line_no);
    }
    if (root != NULL && p.err[0] == '\0') {
        yaml_skip_blank(&p);
        if (p.pos < p.count && p.lines[p.pos].indent == 0 && p.lines[p.pos].len == 3 &&
            memcmp(p.lines[p.pos].text, "...", 3) == 0) {
            p.pos++;
            yaml_skip_blank(&p);
        }
        if (p.pos < p.count) {
            yaml_error(&p, p.lines[p.pos].line_no, "trailing content");
            root = NULL;
        }
    }
    void *result;
    if (root == NULL || p.err[0] != '\0') {
        result = res_err_c(p.err[0] ? p.err : "invalid YAML");
    } else {
        result = res_ok_int(json_to_handle(root));
    }
    free(p.lines);
    free(p.anchors);
    return result;
}

void *stone_yaml_parse(void *s) {
    return yaml_parse_result(str_data(s), str_len(s));
}

static int yaml_plain_safe(const char *s, int len) {
    if (len <= 0) return 0;
    char first = s[0];
    if (first == ' ' || first == '\t' || first == '\n' ||
        first == '-' || first == '?' || first == ':' || first == ',' ||
        first == '[' || first == ']' || first == '{' || first == '}' ||
        first == '#' || first == '&' || first == '*' || first == '!' ||
        first == '|' || first == '>' || first == '\'' || first == '"' ||
        first == '%' || first == '@' || first == '`') return 0;
    if (s[len - 1] == ' ' || s[len - 1] == '\t') return 0;
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7F) return 0;
        if (c == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) return 0;
        if (c == ':' && (i + 1 == len || s[i + 1] == ' ' || s[i + 1] == '\t')) return 0;
    }
    if (yaml_text_equal_ci(s, len, "true") || yaml_text_equal_ci(s, len, "false") ||
        yaml_text_equal_ci(s, len, "yes") || yaml_text_equal_ci(s, len, "no") ||
        yaml_text_equal_ci(s, len, "on") || yaml_text_equal_ci(s, len, "off") ||
        yaml_text_equal_ci(s, len, "null") || (len == 1 && s[0] == '~')) return 0;
    int64_t iv = 0;
    if (yaml_is_int_text(s, len, &iv)) return 0;
    double fv = 0.0;
    if (yaml_is_float_text(s, len, &fv)) return 0;
    return 1;
}

static void yaml_write_quoted(YamlBuf *b, const char *s, int len, char quote) {
    yaml_buf_putc(b, quote);
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (quote == '\'' && c == '\'') {
            yaml_buf_puts(b, "''");
        } else if (quote == '"' && (c == '"' || c == '\\')) {
            yaml_buf_putc(b, '\\');
            yaml_buf_putc(b, (char)c);
        } else if (quote == '"' && c == '\n') {
            yaml_buf_puts(b, "\\n");
        } else if (quote == '"' && c == '\r') {
            yaml_buf_puts(b, "\\r");
        } else if (quote == '"' && c == '\t') {
            yaml_buf_puts(b, "\\t");
        } else if (quote == '"' && c < 0x20) {
            char tmp[8];
            snprintf(tmp, sizeof(tmp), "\\x%02x", c);
            yaml_buf_puts(b, tmp);
        } else {
            yaml_buf_putc(b, (char)c);
        }
    }
    yaml_buf_putc(b, quote);
}

static void yaml_write_string(YamlBuf *b, const char *s, int len) {
    if (yaml_plain_safe(s, len)) {
        yaml_buf_write(b, s, (size_t)len);
    } else {
        yaml_write_quoted(b, s, len, '"');
    }
}

static void yaml_write_scalar(YamlBuf *b, JsonNode *n) {
    switch (n->kind) {
        case JSON_NULL: yaml_buf_puts(b, "null"); break;
        case JSON_BOOL: yaml_buf_puts(b, n->bval ? "true" : "false"); break;
        case JSON_INT: {
            char tmp[32];
            snprintf(tmp, sizeof(tmp), "%" PRId64, n->ival);
            yaml_buf_puts(b, tmp);
            break;
        }
        case JSON_FLOAT: {
            char tmp[64];
            if (n->fval != n->fval) yaml_buf_puts(b, ".nan");
            else if (n->fval == (double)INFINITY) yaml_buf_puts(b, ".inf");
            else if (n->fval == -(double)INFINITY) yaml_buf_puts(b, "-.inf");
            else {
                snprintf(tmp, sizeof(tmp), "%.17g", n->fval);
                yaml_buf_puts(b, tmp);
            }
            break;
        }
        case JSON_STRING: {
            StoneString *ss = (StoneString *)n->sval;
            yaml_write_string(b, ss && ss->data ? ss->data : "", ss ? (int)ss->len : 0);
            break;
        }
        default:
            yaml_buf_puts(b, "null");
            break;
    }
}

static int yaml_is_scalar_node(JsonNode *n) {
    return n->kind == JSON_NULL || n->kind == JSON_BOOL ||
           n->kind == JSON_INT || n->kind == JSON_FLOAT || n->kind == JSON_STRING;
}

static void yaml_write_node(YamlBuf *b, JsonNode *n, int indent) {
    if (n == NULL || n->kind == JSON_NULL) {
        yaml_buf_puts(b, "null\n");
        return;
    }
    if (yaml_is_scalar_node(n)) {
        yaml_write_scalar(b, n);
        yaml_buf_putc(b, '\n');
        return;
    }
    if (n->kind == JSON_OBJECT) {
        if (n->count == 0) {
            yaml_buf_puts(b, "{}\n");
            return;
        }
        for (int i = 0; i < n->count; i++) {
            for (int k = 0; k < indent; k++) yaml_buf_putc(b, ' ');
            StoneString *ks = (StoneString *)n->keys[i];
            yaml_write_string(b, ks && ks->data ? ks->data : "", ks ? (int)ks->len : 0);
            yaml_buf_putc(b, ':');
            JsonNode *v = n->items[i];
            if (yaml_is_scalar_node(v)) {
                yaml_buf_putc(b, ' ');
                yaml_write_scalar(b, v);
                yaml_buf_putc(b, '\n');
            } else if (v->kind == JSON_OBJECT && v->count == 0) {
                yaml_buf_puts(b, " {}\n");
            } else if (v->kind == JSON_ARRAY && v->count == 0) {
                yaml_buf_puts(b, " []\n");
            } else {
                yaml_buf_putc(b, '\n');
                yaml_write_node(b, v, indent + 2);
            }
        }
        return;
    }
    if (n->kind == JSON_ARRAY) {
        if (n->count == 0) {
            yaml_buf_puts(b, "[]\n");
            return;
        }
        for (int i = 0; i < n->count; i++) {
            JsonNode *v = n->items[i];
            for (int k = 0; k < indent; k++) yaml_buf_putc(b, ' ');
            yaml_buf_putc(b, '-');
            if (yaml_is_scalar_node(v)) {
                yaml_buf_putc(b, ' ');
                yaml_write_scalar(b, v);
                yaml_buf_putc(b, '\n');
            } else {
                yaml_buf_putc(b, '\n');
                yaml_write_node(b, v, indent + 2);
            }
        }
        return;
    }
    yaml_buf_puts(b, "null\n");
}

void *stone_yaml_stringify(int64_t value) {
    JsonNode *n = json_from_handle(value);
    YamlBuf b;
    memset(&b, 0, sizeof(b));
    yaml_write_node(&b, n, 0);
    void *s = stone_str_new(b.data ? b.data : "", (int64_t)b.len);
    free(b.data);
    return s;
}
