/* The uploads of the game's packets (src/runtime_golf.c): one carries what waits for all players, and one
 * player's leaving does not lose the others' packets. With arguments it measures instead of testing:
 * rudp-test <round trip ms> <other players> <seconds>. */
#include "../src/runtime_golf.c"
#undef NDEBUG
#include <assert.h>

__thread int runtime_fault_trace;
#ifndef _WIN32
int compat_random(void *buffer,size_t size) { memset(buffer,7,size); return 0; }
#endif
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *nid) { (void)table; (void)count; (void)nid; return 0; }
void runtime_game_golf_wind_room(uint64_t room) { (void)room; }
void runtime_thread_attach_host(const char *name) { (void)name; }
int runtime_golf_lobby_exchange(const uint8_t *request,uint8_t *response,size_t *length) { (void)request; (void)response; (void)length; return 0; }
int runtime_golf_room_exchange(const uint8_t *request,size_t size,uint8_t *response,size_t *length) { (void)request; (void)size; (void)response; (void)length; return 0; }
int runtime_golf_room_message_exchange(const uint8_t *request,size_t size,uint8_t *response,size_t *length) { (void)request; (void)size; (void)response; (void)length; return 0; }

/* The server's part, as server/lobby_registry.py has it: an upload counts whole or not at all. */
enum { SELF=1, ROOM=77, PLAYERS=8, ROWS=8192 };
static int round_trip_ms, gone[PLAYERS+2], lose_reply;
static uint64_t upload_seq;
static int uploads;
static struct { uint16_t peer; uint32_t number; uint64_t late_ms; } rows[ROWS];
static size_t row_count;

static void travel(void) {
    if (round_trip_ms) nanosleep(&(struct timespec){round_trip_ms/2000,round_trip_ms%2000*500000L},NULL);
}
int runtime_golf_transport_exchange(const uint8_t *request,uint8_t *response,size_t *length) {
    travel(); travel();
    memcpy(response,request+20,8);
    memset(response+8,5,16);
    *length=GOLF_TRANSPORT_RESPONSE_BYTES;
    return 200;
}
int runtime_golf_channel_exchange(const uint8_t *request,uint8_t *response,size_t *length) {
    uint16_t member;
    memcpy(&member,request+2,2);
    travel(); travel();
    if (gone[member]) return 404;
    memcpy(response,request+20,8);
    response[8]=request[1]; response[9]=0;
    memcpy(response+10,&member,2);
    memset(response+12,0,8);
    response[12]=response[19]=(uint8_t)member; /* either byte order */
    *length=GOLF_CHANNEL_RESPONSE_MAX;
    return 200;
}
int runtime_golf_peer_exchange(const uint8_t *request,size_t size,uint8_t *response,size_t *length) {
    uint16_t count;
    uint64_t sequence;
    memcpy(&count,request+2,2);
    memcpy(&sequence,request+20,8);
    travel();
    const uint64_t now=golf_rudp_now_ms();
    int status=200;
    if (count) {
        ++uploads;
        const size_t before=row_count;
        size_t offset=GOLF_PEER_REQUEST_MIN;
        for (uint16_t i=0;i<count;++i) {
            uint16_t peer, bytes;
            uint32_t number;
            uint64_t written;
            memcpy(&peer,request+offset+8,2);
            memcpy(&bytes,request+offset+14,2);
            memcpy(&number,request+offset+16,4);
            memcpy(&written,request+offset+20,8);
            offset+=16u+bytes;
            assert(offset<=size && peer>SELF && peer<PLAYERS+2 && row_count<ROWS);
            if (gone[peer]) status=404;
            rows[row_count].peer=peer; rows[row_count].number=number; rows[row_count++].late_ms=now-written;
        }
        assert(offset==size);
        if (status!=200 || sequence!=upload_seq+1) row_count=before; /* refused, or the same one again */
        if (status==200) { assert(sequence==upload_seq || sequence==upload_seq+1); upload_seq=sequence; }
    }
    travel();
    if (status!=200) return status;
    if (lose_reply) { --lose_reply; return 0; }
    memset(response,0,12);
    memcpy(response,&upload_seq,8);
    *length=12;
    return 200;
}

static void room_of(int others) {
    M2LocalRoster roster={.own_id=SELF,.token={9},.count=(uint8_t)others};
    M2LocalRoom room={.id=ROOM,.count=(uint16_t)(others+1)};
    room.members[0].id=SELF;
    for (int i=0;i<others;++i) roster.members[i].id=room.members[i+1].id=(uint16_t)(i+2);
    m2_generation=1;
    m2_peer_roster.generation=m2_room_status_view.generation=1;
    m2_peer_roster.world=m2_room_status_view.world=1;
    m2_peer_roster.roster=roster;
    m2_room_status_view.room=room;
    golf_peer_sockets[0]=(GolfPeerSocket){.id=1,.port=GOLF_P2P_FIRST_PORT};
    golf_rudp_up=1;
    golf_rudp_refresh_lease();
    for (int i=0;i<others;++i) {
        golf_rudp_contexts[i]=(GolfRudpContext){.id=i+1,.socket=1,.port=GOLF_P2P_FIRST_PORT,.member=(uint16_t)(i+2)};
        assert(golf_rudp_peer((uint16_t)(i+2),1));
    }
}
static int write_packet(int player,uint32_t number) {
    uint8_t bytes[15]={0};
    const uint64_t now=golf_rudp_now_ms();
    memcpy(bytes,&number,4);
    memcpy(bytes+4,&now,8);
    return golf_rudp_write(player-1,bytes,sizeof bytes,0)==(int32_t)sizeof bytes;
}
static void connect_all(int others) {
    pthread_mutex_lock(&golf_rudp_lock);
    for (int i=0;i<others*4;++i) {
        assert(golf_rudp_transport_ready());
        golf_rudp_update_channels();
    }
    for (int i=0;i<others;++i) assert(golf_rudp_ready(&golf_rudp_contexts[i]));
    pthread_mutex_unlock(&golf_rudp_lock);
}
static void exchange(void) {
    static uint8_t response[GOLF_PEER_RESPONSE_MAX];
    pthread_mutex_lock(&golf_rudp_lock);
    assert(golf_rudp_transport_ready());
    golf_rudp_packets(response,0);
    pthread_mutex_unlock(&golf_rudp_lock);
}
static void received(size_t at,uint16_t peer,uint32_t number) {
    assert(at<row_count && rows[at].peer==peer && rows[at].number==number);
}

/* The game writes one packet a player and tick, 30 ticks a second; the worker thread sends them. */
static void play(int others,double seconds,uint64_t *worst_ms,size_t *written,size_t *arrived) {
    uint32_t number[PLAYERS+2]={0};
    const size_t first=row_count;
    const uint64_t start=golf_rudp_now_ms();
    *written=0;
    for (int tick=0;tick<(int)(seconds*30);++tick) {
        for (int player=2;player<others+2;++player)
            if (write_packet(player,number[player])) { ++number[player]; ++*written; }
        while (golf_rudp_now_ms()<start+(uint64_t)(tick+1)*1000/30) nanosleep(&(struct timespec){0,1000000},NULL);
    }
    pthread_mutex_lock(&golf_rudp_lock);
    *arrived=row_count-first;
    *worst_ms=0;
    for (size_t i=first;i<row_count;++i) if (rows[i].late_ms>*worst_ms) *worst_ms=rows[i].late_ms;
    pthread_mutex_unlock(&golf_rudp_lock);
}

int main(int argc,char **argv) {
    uint64_t worst;
    size_t written, arrived;
    pthread_t worker;
    if (argc==4) {
        const int others=atoi(argv[2]);
        const double seconds=atof(argv[3]);
        assert(others>0 && others<=PLAYERS);
        round_trip_ms=atoi(argv[1]);
        room_of(others);
        connect_all(others);
        assert(!pthread_create(&worker,NULL,golf_rudp_worker,NULL));
        play(others,seconds,&worst,&written,&arrived);
        printf("round trip %d ms, %d others: the game wrote %.0f packets in 10 s, %.0f arrived, the last after %llu ms, the slowest after %llu ms\n",
               round_trip_ms,others,(double)written*10/seconds,(double)arrived*10/seconds,
               (unsigned long long)rows[row_count-1].late_ms,(unsigned long long)worst);
        return 0;
    }

    /* Everything that waits goes at once, in the order it was written. */
    room_of(3);
    connect_all(3);
    assert(write_packet(2,1) && write_packet(3,1) && write_packet(4,1) && write_packet(2,2));
    exchange();
    assert(uploads==1 && row_count==4);
    received(0,2,1); received(1,3,1); received(2,4,1); received(3,2,2);

    /* The answer is lost: the same upload again, which counts once. */
    lose_reply=1;
    assert(write_packet(3,2) && write_packet(2,3));
    exchange();
    assert(write_packet(4,2)); /* waits for the next upload */
    exchange();
    assert(uploads==3 && row_count==6 && upload_seq==2);
    exchange();
    assert(row_count==7);
    received(4,3,2); received(5,2,3); received(6,4,2);

    /* Player 3 leaves: the upload is refused whole. The others' packets still arrive, in their order. */
    assert(write_packet(2,4) && write_packet(3,3) && write_packet(4,3) && write_packet(3,4) && write_packet(2,5));
    gone[3]=1;
    exchange();
    assert(row_count==7);
    assert(write_packet(4,4));
    for (int i=0;i<4;++i) exchange();
    assert(row_count==11 && !golf_rudp_pending_size && !golf_rudp_pending_split && !golf_rudp_tx.head);
    received(7,2,4); received(8,2,5); received(9,4,3); received(10,4,4);

    /* An upload for the one who has left alone is dropped, as before. */
    assert(write_packet(3,5));
    exchange();
    assert(row_count==11 && !golf_rudp_pending_size);
    gone[3]=0;

    /* Three others, 40 ms away: what the game writes arrives. With one player an upload a quarter of it did. */
    round_trip_ms=40;
    assert(!pthread_create(&worker,NULL,golf_rudp_worker,NULL));
    play(3,2,&worst,&written,&arrived);
    assert(written==180 && arrived*3>written*2);
    puts("rudp-test: ok");
    return 0;
}
