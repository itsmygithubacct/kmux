/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "access.h"
#include <grp.h>
#include <pwd.h>
#include <unistd.h>

typedef struct { KmAccessId id; bool read_only; } Entry;
static KmList entries; /* users by number, then groups */

static bool same(KmAccessId a, KmAccessId b) { return a.id==b.id && a.group==b.group; }
static bool before(KmAccessId a, KmAccessId b) { return a.group==b.group?a.id<b.id:b.group; }
static Entry *find(KmAccessId id) {
    for(size_t i=0;i<entries.count;++i) { Entry *e=entries.items[i]; if(same(e->id,id)) return e; }
    return NULL;
}
static void insert(KmAccessId id) {
    size_t at=0;
    if(find(id)) return;
    while(at<entries.count && before(((Entry *)entries.items[at])->id,id)) ++at;
    Entry *e=km_alloc(sizeof(*e)); e->id=id; km_list_insert(&entries,at,e);
}
static void start(void) { if(!entries.count) { insert((KmAccessId){.id=0}); insert((KmAccessId){.id=getuid()}); } }
bool km_access_known(KmAccessId id) { start(); return find(id)!=NULL; }
static const Entry *entry_for(const KmClient *client) {
    start();
    if(client->user==(uid_t)-1) return NULL;
    const Entry *e=find((KmAccessId){.id=client->user});
    return e || client->group==(gid_t)-1?e:find((KmAccessId){.id=client->group,.group=true});
}
bool km_access_join(KmClient *client) {
    const Entry *e=entry_for(client);
    if(e && e->read_only) client->flags|=KM_CLIENT_READONLY;
    return e!=NULL;
}
static void update(void) {
    for(size_t i=km_server.clients.count;i;--i) {
        KmClient *client=km_server.clients.items[i-1]; const Entry *e=entry_for(client);
        if(!e) km_client_exit(client,1,"access not allowed");
        else if(e->read_only) client->flags|=KM_CLIENT_READONLY;
        else client->flags&=~(unsigned)KM_CLIENT_READONLY;
    }
}
void km_access_allow(KmAccessId id) { start(); insert(id); }
void km_access_deny(KmAccessId id) { Entry *e=find(id); if(e) { km_list_remove(&entries,e); km_free(e); update(); } }
void km_access_write(KmAccessId id, bool allowed) { Entry *e=find(id); if(e) { e->read_only=!allowed; update(); } }
void km_access_print(KmItem *item) {
    start();
    for(size_t i=0;i<entries.count;++i) {
        const Entry *e=entries.items[i]; const char *name=NULL;
        if(!e->id.group && !e->id.id) continue; /* root goes without saying */
        if(e->id.group) { const struct group *g=getgrgid(e->id.id); if(g) name=g->gr_name; }
        else { const struct passwd *user=getpwuid(e->id.id); if(user) name=user->pw_name; }
        km_item_print(item,"%s (%c,%c)",name?name:"unknown",e->id.group?'G':'U',e->read_only?'R':'W');
    }
}
