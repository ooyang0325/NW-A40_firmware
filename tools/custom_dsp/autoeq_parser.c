#include "dsp_internal.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef __linux__
#include <fcntl.h>
#include <unistd.h>
#endif

static char *trim(char *s) {
    char *e;
    while (isspace((unsigned char)*s)) ++s;
    e = s+strlen(s);
    while (e>s && isspace((unsigned char)e[-1])) --e;
    *e = 0; return s;
}

static int keyeq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a++) != tolower((unsigned char)*b++)) return 0;
    }
    return *a == *b;
}

static int decimal(const char *s, double *value) {
    char *end;
    double v;
    while (isspace((unsigned char)*s)) ++s;
    v = strtod(s,&end);
    if (end == s) return 0;
    *value = v;
    return 1;
}

static int field(const char *s, const char *key, double *value) {
    size_t n = strlen(key), i;
    const char *p = s;
    while (*p) {
        while (isspace((unsigned char)*p)) ++p;
        for (i = 0; i < n && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)key[i]); ++i) {}
        if (i == n) { const char *q = p+n; if (isspace((unsigned char)*q) || *q == '=' || *q == ':') { if (*q == '=' || *q == ':') ++q; if (decimal(q,value)) return 1; } }
        while (*p && !isspace((unsigned char)*p)) ++p;
    }
    return 0;
}

static int onoff(const char *s) { return keyeq(s,"on") || keyeq(s,"true") || keyeq(s,"1") || keyeq(s,"yes"); }

static int ftype(const char *s, dsp_filter_type *t) {
    if (keyeq(s,"PK") || keyeq(s,"PEAK") || keyeq(s,"peaking")) *t = DSP_PEAK;
    else if (keyeq(s,"LS") || keyeq(s,"LSC") || keyeq(s,"LSQ") || keyeq(s,"LOW_SHELF")) *t = DSP_LOW_SHELF;
    else if (keyeq(s,"HS") || keyeq(s,"HSC") || keyeq(s,"HSQ") || keyeq(s,"HIGH_SHELF")) *t = DSP_HIGH_SHELF;
    else if (keyeq(s,"LP") || keyeq(s,"LPQ") || keyeq(s,"LOW_PASS")) *t = DSP_LOW_PASS;
    else if (keyeq(s,"HP") || keyeq(s,"HPQ") || keyeq(s,"HIGH_PASS")) *t = DSP_HIGH_PASS;
    else return 0;
    return 1;
}

static int filter_line(char *line, dsp_config *config) {
    char *p, *end, *type, *tail;
    dsp_filter f;
    int index=0;
    double v;
    if (!line || !config) return 0;
    p = line;
    while (*p && !isspace((unsigned char)*p)) ++p;
    while (isspace((unsigned char)*p)) ++p;
    end=p; while (*end>='0' && *end<='9') { index=index*10+(*end-'0'); if (index>DSP_MAX_FILTERS) return 0; ++end; }
    if (end == p || index < 1 || index > DSP_MAX_FILTERS) return 0;
    p = end; while (isspace((unsigned char)*p)) ++p; if (*p != ':') return 0; ++p;
    p = trim(p); if (!*p) return 0;
    type = p; while (*p && !isspace((unsigned char)*p)) ++p;
    if (*p) *p++ = 0;
    if (!keyeq(type,"ON") && !keyeq(type,"OFF")) return 0;
    p = trim(p); type = p; while (*p && !isspace((unsigned char)*p)) ++p;
    if (*p) *p++ = 0;
    dsp_filter_init(&f);
    if (!ftype(type,&f.type)) return 0;
    tail = line;
    while (*tail && *tail != ':') ++tail;
    if (*tail) { ++tail; tail = trim(tail); f.enabled = keyeq(tail,"ON"); }
    if (!field(p,"Fc",&v)) return 0;
    f.frequency = v;
    if (field(p,"Gain",&v)) f.gain_db = v;
    if (field(p,"Q",&v)) f.q = v;
    if (f.frequency <= 0 || f.frequency >= 192000.0 || f.q <= 0 || f.gain_db < -60 || f.gain_db > 60) return 0;
    if (config->eq.count >= DSP_MAX_BANDS) return 0;
    config->eq.filters[config->eq.count++] = f;
    config->eq.enabled = 1;
    return 1;
}

static int read_text(FILE *f, char **text) {
    long n; char *s;
    *text = NULL; if (!f) return DSP_ERROR;
    if (fseek(f,0,SEEK_END) || (n=ftell(f)) < 0 || n > 1024*1024 || fseek(f,0,SEEK_SET)) { fclose(f); return DSP_ERROR; }
    s = (char *)malloc((size_t)n+1); if (!s) { fclose(f); return DSP_ERROR; }
    if (fread(s,1,(size_t)n,f) != (size_t)n) { free(s); fclose(f); return DSP_ERROR; }
    fclose(f); s[n] = 0; *text = s; return DSP_OK;
}

int dsp_config_text(const char *path, char **text) {
    if (!path || !text) return DSP_ERROR;
    return read_text(fopen(path,"rb"),text);
}

int dsp_parse_autoeq(const char *text, dsp_config *config) {
    char *copy, *line, *next, *p, *v;
    int found = 0, bad = 0;
    if (!text || !config) return DSP_ERROR;
    copy = (char *)malloc(strlen(text)+1); if (!copy) return DSP_ERROR;
    strcpy(copy,text); line = copy;
    config->eq.count = 0; config->eq.enabled = 0;
    while (line && *line) {
        next = strchr(line,'\n'); if (next) *next++ = 0;
        p = trim(line); if (!*p || *p == '#' || *p == ';') { line = next; continue; }
        if ((v = strchr(p,'#')) != NULL) *v = 0;
        if ((v = strchr(p,';')) != NULL) *v = 0;
        if (strstr(p,"Filter ") == p || strstr(p,"filter ") == p || strstr(p,"FILTER ") == p) {
            if (filter_line(p,config)) ++found;
            else bad=1;
        } else if (strstr(p,"Preamp:") == p || strstr(p,"preamp:") == p || strstr(p,"PREAMP:") == p) {
            double db; v = strchr(p,':'); if (v && decimal(v+1,&db)) { config->eq.preamp_db = db; ++found; }
        }
        line = next;
    }
    free(copy); return found && !bad ? DSP_OK : DSP_ERROR;
}

int dsp_preset_name_valid(const char *name) {
    size_t i, n=strlen(name);
    if (n<5 || n>DSP_PRESET_NAME_MAX || !keyeq(name+n-4,".txt") ||
        strstr(name,"..") || isspace((unsigned char)name[0])) return 0;
    for (i=0;i<n;++i) {
        unsigned char ch=(unsigned char)name[i];
        if (ch<32 || ch==127 || strchr("/\\:;#",ch)) return 0;
    }
    return 1;
}

static char *ini_content(char *line) {
    char *p=trim(line), *comment;
    if (!*p || *p=='#' || *p==';' || *p=='[') return NULL;
    if ((comment=strchr(p,'#'))!=NULL) *comment=0;
    if ((comment=strchr(p,';'))!=NULL) *comment=0;
    return p;
}

static char *ini_value(char *line, char **key) {
    char *v=strchr(line,'=');
    if (!v) v=strchr(line,':');
    if (!v) return NULL;
    *v++=0;
    *key=trim(line);
    return trim(v);
}

static int binary_option(const char *value) {
    if (strcmp(value,"0")==0) return 0;
    if (strcmp(value,"1")==0) return 1;
    return -1;
}

static int read_ini_switch(const char *path, const char *name, int (*parse)(const char *), int *enabled) {
    char *text, *line, *next;
    if (dsp_config_text(path,&text)!=DSP_OK) return DSP_ERROR;
    *enabled=1;
    for (line=text; line && *line; line=next) {
        char *key, *v, *p;
        next=strchr(line,'\n'); if (next) *next++=0;
        p=ini_content(line);
        if (p && (v=ini_value(p,&key)) && keyeq(key,name)) {
            int value=parse(v);
            if (value>=0) *enabled=value;
        }
    }
    free(text);
    return DSP_OK;
}

int dsp_read_usb_to_bt(const char *path, int *enabled) {
    return read_ini_switch(path,"usb_to_bt",onoff,enabled);
}

int dsp_read_ldac_24bit(const char *path, int *enabled) {
    return read_ini_switch(path,"ldac_24bit",binary_option,enabled);
}

static int parse_ini(const char *text, dsp_config *config, char *preset, int *eq_option) {
    char *copy, *line, *next, *p, *v, *key;
    int found = 0, filters_seen=0, bad=0, eq=-1;
    if (!text || !config) return DSP_ERROR;
    copy = (char *)malloc(strlen(text)+1); if (!copy) return DSP_ERROR;
    strcpy(copy,text); line = copy;
    while (line && *line) {
        next = strchr(line,'\n'); if (next) *next++ = 0;
        p = ini_content(line); if (!p) { line = next; continue; }
        if (strstr(p,"Filter ") == p || strstr(p,"filter ") == p || strstr(p,"FILTER ") == p) {
            if (!filters_seen) { config->eq.count=0; config->eq.enabled=0; filters_seen=1; }
            if (filter_line(p,config)) ++found; else bad=1;
            line = next; continue;
        }
        v = ini_value(p,&key); if (!v) { line = next; continue; }
        if (keyeq(key,"preamp")) { config->eq.preamp_db = atof(v); ++found; }
        else if (keyeq(key,"manual_preamp")) { config->manual_preamp_db = atof(v); ++found; }
        else if (keyeq(key,"auto_preamp")) { config->eq.auto_preamp = onoff(v); ++found; }
        else if (keyeq(key,"tuning")) {
            if (keyeq(v,"off")) config->tuning=DSP_TUNING_OFF;
            else if (keyeq(v,"wm1a")) config->tuning=DSP_TUNING_WM1A;
            else if (keyeq(v,"wm1z")) config->tuning=DSP_TUNING_WM1Z;
            else if (keyeq(v,"dmpz1")) config->tuning=DSP_TUNING_DMPZ1;
            else bad=1;
            ++found;
        } else if (keyeq(key,"resampler")) {
            if (keyeq(v,"neon")) config->resampler=DSP_RESAMPLER_NEON;
            else if (keyeq(v,"soxr_hq")) config->resampler=DSP_RESAMPLER_SOXR_HQ;
            else if (keyeq(v,"soxr_vhq")) config->resampler=DSP_RESAMPLER_SOXR_VHQ;
            else bad=1;
            ++found;
        } else if (keyeq(key,"resampler_phase")) {
            if (keyeq(v,"linear")) config->resampler_phase=DSP_RESAMPLER_LINEAR;
            else if (keyeq(v,"min_phase")) config->resampler_phase=DSP_RESAMPLER_MIN_PHASE;
            else bad=1;
            ++found;
        }
        else if (keyeq(key,"eq")) { eq = onoff(v); ++found; }
        else if (keyeq(key,"preset")) {
            if (!*v || keyeq(v,"none")) { if (preset) *preset=0; }
            else if (!dsp_preset_name_valid(v)) bad=1;
            else if (preset) strcpy(preset,v);
            ++found;
        }
        else if (keyeq(key,"bypass")) { config->bypass = onoff(v); ++found; }
        else if (keyeq(key,"usb_to_bt")) { config->usb_to_bt = onoff(v); ++found; }
        else if (keyeq(key,"ldac_24bit")) {
            int value=binary_option(v);
            if (value<0) bad=1;
            else config->ldac_24bit=value;
            ++found;
        }
        else if (keyeq(key,"limiter")) { config->limiter = onoff(v); ++found; }
        else if (keyeq(key,"balance")) { config->balance = atof(v); ++found; }
        else if (keyeq(key,"crossfeed")) {
            if (keyeq(v,"off")) config->crossfeed.preset = DSP_CROSS_OFF;
            else if (keyeq(v,"default")) config->crossfeed.preset = DSP_CROSS_DEFAULT;
            else if (keyeq(v,"chu") || keyeq(v,"chu_moy")) config->crossfeed.preset = DSP_CROSS_CHU_MOY;
            else if (keyeq(v,"jan") || keyeq(v,"jan_meier")) config->crossfeed.preset = DSP_CROSS_JAN_MEIER;
            else if (keyeq(v,"custom")) config->crossfeed.preset = DSP_CROSS_CUSTOM;
            ++found;
        } else if (keyeq(key,"cutoff")) { config->crossfeed.cutoff_hz = atof(v); ++found; }
        else if (keyeq(key,"feed")) { config->crossfeed.feed_db = atof(v); ++found; }
        else if (keyeq(key,"replaygain")) {
            if (keyeq(v,"off")) config->replaygain.mode = DSP_RG_OFF;
            else if (keyeq(v,"track")) config->replaygain.mode = DSP_RG_TRACK;
            else if (keyeq(v,"album")) config->replaygain.mode = DSP_RG_ALBUM;
            ++found;
        } else if (keyeq(key,"prevent_clipping")) { config->replaygain.prevent_clipping = onoff(v); ++found; }
        else if (keyeq(key,"fallback_gain")) { config->replaygain.fallback_db = atof(v); ++found; }
        line = next;
    }
    if (eq>=0) config->eq.enabled=eq;
    if (eq_option) *eq_option=eq;
    free(copy); return found && !bad ? DSP_OK : DSP_ERROR;
}

int dsp_parse_ini(const char *text, dsp_config *config) {
    return parse_ini(text,config,NULL,NULL);
}

int dsp_parse_autoeq_file(const char *path, dsp_config *config) {
    char *s; int result;
    if (dsp_config_text(path,&s) != DSP_OK) return DSP_ERROR;
    result = dsp_parse_autoeq(s,config); free(s); return result;
}

static int load_preset(const char *dir, size_t length, const char *name, dsp_config *config) {
    char *path, *text;
    FILE *f;
    int result;
    dsp_config candidate=*config;
    path=(char *)malloc(length+strlen(name)+1);
    if (!path) return DSP_ERROR;
    memcpy(path,dir,length); strcpy(path+length,name);
#ifdef __linux__
    {
        int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
        f=fd<0 ? NULL : fdopen(fd,"rb");
        if (fd>=0 && !f) close(fd);
    }
#else
    f=fopen(path,"rb");
#endif
    free(path);
    if (read_text(f,&text)!=DSP_OK) return DSP_ERROR;
    candidate.eq.preamp_db=0;
    result=dsp_parse_autoeq(text,&candidate);
    free(text);
    if (result==DSP_OK) config->eq=candidate.eq;
    return result;
}

static int parse_ini_file(const char *path, dsp_config *config, char *loaded_preset) {
    char *s, preset[DSP_PRESET_NAME_MAX+1]="";
    const char *slash, *back;
    dsp_config parsed;
    int result, eq;
    size_t length;
    if (!config || dsp_config_text(path,&s)!=DSP_OK) return DSP_ERROR;
    parsed=*config;
    result=parse_ini(s,&parsed,preset,&eq);
    free(s);
    if (result!=DSP_OK) return result;
    if (*preset) {
        slash=strrchr(path,'/');
        back=strrchr(path,'\\');
        if (back && (!slash || back>slash)) slash=back;
        length=slash ? (size_t)(slash-path)+1 : 0;
        if (load_preset(path,length,preset,&parsed)!=DSP_OK) {
            const char *other=length==sizeof(DSP_CONTENTS_DIR) &&
                strncmp(path,DSP_CONTENTS_DIR "/",length)==0 ? DSP_DATA_DIR "/" : DSP_CONTENTS_DIR "/";
            /* A missing or malformed preset must not block other controls. */
            if (load_preset(other,strlen(other),preset,&parsed)!=DSP_OK) *preset=0;
        }
        if (eq>=0) parsed.eq.enabled=eq;
    }
    *config=parsed;
    if (loaded_preset) strcpy(loaded_preset,preset);
    return DSP_OK;
}

int dsp_parse_ini_file(const char *path, dsp_config *config) { return parse_ini_file(path,config,NULL); }

int dsp_parse_config_with_preset(const char *path, dsp_config *config, char *preset) {
    const char *ext;
    if (!path) return DSP_ERROR;
    if (preset) *preset=0;
    ext = strrchr(path,'.');
    return ext && (keyeq(ext,".ini") || keyeq(ext,".cfg")) ?
        parse_ini_file(path,config,preset) : dsp_parse_autoeq_file(path,config);
}

int dsp_parse_config_file(const char *path, dsp_config *config) {
    return dsp_parse_config_with_preset(path,config,NULL);
}
