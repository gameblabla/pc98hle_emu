#include "host/json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *p; } Cursor;

static JsonVal *parse_value(Cursor *c);

static void skip_ws(Cursor *c){
    while(*c->p == ' ' || *c->p == '\t' || *c->p == '\n' || *c->p == '\r') c->p++;
}

static JsonVal *node(enum JsonType t){
    JsonVal *v = (JsonVal*)calloc(1,sizeof(*v));
    if(v) v->type = t;
    return v;
}

/* Decodes a quoted string, resolving the escapes JSON-RPC actually uses.
   \uXXXX is emitted as UTF-8; surrogate pairs are not recombined. */
static char *parse_string(Cursor *c){
    if(*c->p != '"') return NULL;
    c->p++;

    size_t cap = 32, len = 0;
    char *s = (char*)malloc(cap);
    if(!s) return NULL;

    while(*c->p && *c->p != '"'){
        char out[4];
        int n = 1;
        if(*c->p == '\\'){
            c->p++;
            switch(*c->p){
                case 'n': out[0]='\n'; break;
                case 't': out[0]='\t'; break;
                case 'r': out[0]='\r'; break;
                case 'b': out[0]='\b'; break;
                case 'f': out[0]='\f'; break;
                case 'u': {
                    unsigned cp = 0;
                    for(int i=0;i<4 && c->p[1];i++){
                        char h = c->p[1];
                        unsigned d = (h>='0'&&h<='9') ? (unsigned)(h-'0')
                                   : (h>='a'&&h<='f') ? (unsigned)(h-'a'+10)
                                   : (h>='A'&&h<='F') ? (unsigned)(h-'A'+10) : 0u;
                        cp = cp*16u + d;
                        c->p++;
                    }
                    if(cp < 0x80){ out[0]=(char)cp; n=1; }
                    else if(cp < 0x800){ out[0]=(char)(0xC0|(cp>>6)); out[1]=(char)(0x80|(cp&0x3F)); n=2; }
                    else { out[0]=(char)(0xE0|(cp>>12)); out[1]=(char)(0x80|((cp>>6)&0x3F)); out[2]=(char)(0x80|(cp&0x3F)); n=3; }
                    break;
                }
                default: out[0] = *c->p; break;
            }
            c->p++;
        } else {
            out[0] = *c->p++;
        }

        if(len + n + 1 > cap){
            cap *= 2;
            char *q = (char*)realloc(s,cap);
            if(!q){ free(s); return NULL; }
            s = q;
        }
        memcpy(s+len,out,n);
        len += n;
    }
    if(*c->p == '"') c->p++;
    s[len] = 0;
    return s;
}

static JsonVal *parse_container(Cursor *c, enum JsonType type){
    char close = type == JSON_OBJ ? '}' : ']';
    c->p++;

    JsonVal *v = node(type);
    if(!v) return NULL;
    JsonVal *tail = NULL;

    skip_ws(c);
    if(*c->p == close){ c->p++; return v; }

    for(;;){
        skip_ws(c);
        char *key = NULL;
        if(type == JSON_OBJ){
            key = parse_string(c);
            skip_ws(c);
            if(*c->p == ':') c->p++;
            skip_ws(c);
        }

        JsonVal *item = parse_value(c);
        if(!item){ free(key); json_free(v); return NULL; }
        item->key = key;

        if(tail) tail->next = item;
        else v->child = item;
        tail = item;

        skip_ws(c);
        if(*c->p == ','){ c->p++; continue; }
        if(*c->p == close) c->p++;
        break;
    }
    return v;
}

static JsonVal *parse_value(Cursor *c){
    skip_ws(c);
    switch(*c->p){
        case '{': return parse_container(c,JSON_OBJ);
        case '[': return parse_container(c,JSON_ARR);
        case '"': {
            JsonVal *v = node(JSON_STR);
            if(!v) return NULL;
            v->str = parse_string(c);
            return v;
        }
        case 't': c->p += 4; { JsonVal *v = node(JSON_BOOL); if(v) v->num = 1; return v; }
        case 'f': c->p += 5; return node(JSON_BOOL);
        case 'n': c->p += 4; return node(JSON_NULL);
        default: {
            char *end = NULL;
            double d = strtod(c->p,&end);
            if(end == c->p) return NULL;
            c->p = end;
            JsonVal *v = node(JSON_NUM);
            if(v) v->num = d;
            return v;
        }
    }
}

JsonVal *json_parse(const char *text){
    if(!text) return NULL;
    Cursor c = { text };
    return parse_value(&c);
}

void json_free(JsonVal *v){
    while(v){
        JsonVal *next = v->next;
        json_free(v->child);
        free(v->str);
        free(v->key);
        free(v);
        v = next;
    }
}

const JsonVal *json_get(const JsonVal *obj, const char *key){
    if(!obj || obj->type != JSON_OBJ || !key) return NULL;
    for(const JsonVal *c = obj->child; c; c = c->next){
        if(c->key && strcmp(c->key,key) == 0) return c;
    }
    return NULL;
}

const char *json_str(const JsonVal *obj, const char *key, const char *fallback){
    const JsonVal *v = json_get(obj,key);
    return (v && v->type == JSON_STR && v->str) ? v->str : fallback;
}

double json_num(const JsonVal *obj, const char *key, double fallback){
    const JsonVal *v = json_get(obj,key);
    if(!v) return fallback;
    if(v->type == JSON_NUM || v->type == JSON_BOOL) return v->num;
    if(v->type == JSON_STR && v->str) return strtod(v->str,NULL);
    return fallback;
}

void json_append(char **out, size_t *len, size_t *cap, const char *s){
    if(!s) return;
    size_t n = strlen(s);
    if(*len + n + 1 > *cap){
        size_t want = *cap ? *cap : 256;
        while(want < *len + n + 1) want *= 2;
        char *q = (char*)realloc(*out,want);
        if(!q) return;
        *out = q; *cap = want;
    }
    memcpy(*out + *len, s, n);
    *len += n;
    (*out)[*len] = 0;
}

void json_escape(char **out, size_t *len, size_t *cap, const char *s){
    json_append(out,len,cap,"\"");
    for(const char *p = s ? s : ""; *p; p++){
        char buf[8];
        unsigned char ch = (unsigned char)*p;
        switch(ch){
            case '"':  json_append(out,len,cap,"\\\""); continue;
            case '\\': json_append(out,len,cap,"\\\\"); continue;
            case '\n': json_append(out,len,cap,"\\n"); continue;
            case '\r': json_append(out,len,cap,"\\r"); continue;
            case '\t': json_append(out,len,cap,"\\t"); continue;
            default: break;
        }
        if(ch < 0x20){
            snprintf(buf,sizeof(buf),"\\u%04x",ch);
            json_append(out,len,cap,buf);
            continue;
        }
        buf[0] = (char)ch; buf[1] = 0;
        json_append(out,len,cap,buf);
    }
    json_append(out,len,cap,"\"");
}
