#include "internal.h"
#include "observations.h"
#include "work.h"
/* Wrapped documents share painting and clamp scroll when their length changes. */
static void native_workspace_text(struct kt_canvas *c, const char *text, size_t length, size_t *scroll) {
    int pass;
    if (!text || c->height<2 || c->width<1) return;
    for (pass=0;pass<2;pass++) {
        size_t offset=0,line=0;
        int x=0,y=1;
        while (offset<length && (!pass || y<c->height)) {
            uint32_t cp;
            size_t used=kt_utf8_decode(text+offset,length-offset,&cp);
            int width;
            if (!used) break;
            offset+=used;
            if (cp=='\n') { x=0; if (line++>=*scroll && pass) y++; continue; }
            if (cp<32 || cp==127) cp=' ';
            width=kt_codepoint_width(cp);
            if (width<0 || (!c->unicode && cp>126)) { cp='?'; width=1; }
            if (x+width>c->width) { x=0; if (line++>=*scroll && pass) y++; }
            if (pass && y>=c->height) break;
            if (pass && line>=*scroll) kt_put(c,x,y,cp,KT_BASE);
            x+=width;
        }
        if (!pass) {
            size_t visible=(size_t)(c->height-1),maximum=line+1>visible ? line+1-visible : 0;
            if (*scroll>maximum) *scroll=maximum;
        }
    }
}

void native_workspace_evidence_text(struct app *app, struct kt_canvas *c, size_t *scroll) {
    struct native_evidence *e=app->evidence;
    const char *state="unavailable";
    size_t i;
    if (!e || !e->run[0]) { kt_text(c,(struct kt_rect){0,0,c->width,1},"No selected recorded run",KT_WARNING); return; }
    if ((i=run_index(app,e->run))!=SIZE_MAX) state=app->workflows->runs[i].state;
    canvas_text(c,0,0,c->width,e->stale || e->verdict==3 ? KT_WARNING : KT_STRONG,"%s / %s%s / %s",
        e->stale ? "STALE EVIDENCE" : !e->text ? "LOADING EVIDENCE" : e->verdict==2 ? "VERIFIED ARTIFACTS" :
        e->verdict==3 ? "ARTIFACTS REFUSED" : c->width<60 ? "OBSERVED" : "OBSERVED EVIDENCE",
        c->width<60 ? "" : "run ",state,e->step);
    if (e->text) native_workspace_text(c,e->text,e->length,scroll);
    else kt_text(c,(struct kt_rect){0,1,c->width,1},e->stale ? "Complete evidence unavailable" : "Reading run, output and artifact records",KT_WARNING);
}
