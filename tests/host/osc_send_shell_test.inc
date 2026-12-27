/* Exercise the production command with controlled clock, transport and input. */
#define SOLAR_OS_SHELL_IO_KIND_PORT 1
struct solar_os_net_session {
    solar_os_net_session_cancel_fn cancel;
    void *user;
    bool query, tcp;
    uint8_t reply[4 + SOLAR_OS_OSC_PACKET_MAX];
    size_t reply_len, reply_offset;
};
static unsigned tx_count, sessions, destroyed, resolves, sends, failed_send, send_delay;
static bool bad_resolve, bad_create, bad_open, port_input, drop_reply;
static uint64_t cancel_at, disconnect_at;
static uint8_t cancel_key;
static struct {uint64_t time;size_t size;uint8_t data[4 + SOLAR_OS_OSC_PACKET_MAX];} packets[256];
static void send_tests(void);
static void query_shell_tests(void);
static const char *run(const char *line);
static int solar_os_shell_io_kind(solar_os_shell_io_t *io) { (void)io;return port_input?1:0; }
static size_t read_cancel(char *out) { if(cancel_at && now_ms>=cancel_at){*out=(char)cancel_key;cancel_at=0;return 1;}return 0; }
static size_t solar_os_input_read_chars(char *out,size_t n) { (void)n;return read_cancel(out); }
static esp_err_t solar_os_port_read(int *port,uint8_t *out,size_t n,uint32_t timeout,size_t *count)
{ (void)port;(void)n;(void)timeout;*count=0;if(disconnect_at && now_ms>=disconnect_at)return ESP_FAIL;*count=read_cancel((char*)out);return ESP_OK; }
void vTaskDelay(TickType_t ticks) { now_ms+=ticks;assert(now_ms<100000); }
esp_err_t solar_os_net_resolve_host(const char *host,char *out,size_t n)
{ assert(*host);resolves++;strlcpy(out,"127.0.0.1",n);return bad_resolve?ESP_ERR_NOT_FOUND:ESP_OK; }
esp_err_t solar_os_net_session_create(const char *owner,solar_os_net_session_cancel_fn cancel,void *user,solar_os_net_session_t **out)
{ assert(!strcmp(owner,"osc-send") || !strcmp(owner,"osc-query") || !strcmp(owner,"osc-parameter"));*out=NULL;if(bad_create)return ESP_ERR_NO_MEM;*out=calloc(1,sizeof(**out));assert(*out);(*out)->cancel=cancel;(*out)->user=user;(*out)->query=strcmp(owner,"osc-send")!=0;sessions++;return ESP_OK; }
esp_err_t solar_os_net_session_udp_open(solar_os_net_session_t *s,uint16_t port,uint32_t *handle)
{ assert(s && !port);*handle=1;return bad_open?ESP_FAIL:ESP_OK; }
static solar_os_osc_remote_info_t mock_subscription;
static bool mock_job_running;
static unsigned mock_job_starts;
static solar_os_osc_served_info_t mock_served;

bool solar_os_jobs_get_by_name(const char *name, solar_os_job_status_t *status)
{
    assert(!strcmp(name, "osc"));
    status->state = mock_job_running ? SOLAR_OS_JOB_RUNNING : SOLAR_OS_JOB_STOPPED;
    return true;
}

esp_err_t solar_os_jobs_start(solar_os_context_t *ctx, const char *name, int argc, char **argv)
{
    (void)ctx;
    assert(!strcmp(name, "osc") && argc == 1 && !strcmp(argv[0], "osc") && !mock_job_running);
    mock_job_running = true;
    ++mock_job_starts;
    return ESP_OK;
}

bool solar_os_osc_job_served_subscription_at(size_t index, solar_os_osc_served_info_t *info)
{
    if (index || !mock_served.id) return false;
    *info = mock_served;
    return true;
}

esp_err_t solar_os_osc_job_subscribe(const solar_os_osc_remote_config_t *config, uint32_t *id)
{
    if (!mock_job_running) return ESP_ERR_INVALID_STATE;
    assert(!mock_subscription.id);
    mock_subscription = (solar_os_osc_remote_info_t){
        .id=42, .remote_id=7, .config=*config, .active=true,
    };
    *id=42;
    return ESP_OK;
}

esp_err_t solar_os_osc_job_unsubscribe(uint32_t id)
{
    if (mock_subscription.id != id) return ESP_ERR_NOT_FOUND;
    mock_subscription.id = 0;
    return ESP_OK;
}

bool solar_os_osc_job_subscription_get(uint32_t id, solar_os_osc_remote_info_t *info)
{
    if (!mock_subscription.id || id != mock_subscription.id) return false;
    *info = mock_subscription;
    return true;
}

bool solar_os_osc_job_subscription_at(size_t index, solar_os_osc_remote_info_t *info)
{
    return index == 0 && solar_os_osc_job_subscription_get(mock_subscription.id, info);
}

const char *solar_os_osc_remote_kind_name(solar_os_osc_remote_kind_t kind)
{
    assert(kind == SOLAR_OS_OSC_REMOTE_PARAMETER);
    return "parameter";
}

esp_err_t solar_os_net_session_udp_send(solar_os_net_session_t *s,uint32_t handle,const char *host,uint16_t port,const void *data,size_t n,uint32_t timeout)
{
 assert(s && handle==1 && !strcmp(host,"127.0.0.1") && port==9000 && timeout==100 && !s->cancel(s->user));
 if(++sends==failed_send)return ESP_FAIL;
 assert(tx_count<256 && n<=512);packets[tx_count].time=now_ms;packets[tx_count].size=n;memcpy(packets[tx_count++].data,data,n);
 if(s->query) {
    s->reply_offset=s->reply_len=0;
    if(drop_reply)drop_reply=false;
    else assert(solar_os_osc_query_packet(data,n,s->reply,sizeof(s->reply),&s->reply_len)==ESP_OK);
 }
 now_ms+=send_delay;return ESP_OK;
}
esp_err_t solar_os_net_session_tcp_begin(solar_os_net_session_t *s,const char *host,uint16_t port,
                                        bool no_delay,bool keepalive,uint32_t *handle)
{
    assert(s && !strcmp(host,"127.0.0.1") && port==9000 && no_delay && keepalive);
    s->tcp=true; *handle=1;
    return bad_open?ESP_FAIL:ESP_OK;
}
esp_err_t solar_os_net_session_tcp_poll(solar_os_net_session_t *s,uint32_t handle,bool *connected)
{ assert(s && s->tcp && handle==1);*connected=true;return ESP_OK; }
esp_err_t solar_os_net_session_tcp_send(solar_os_net_session_t *s,uint32_t handle,const void *data,size_t n,uint32_t timeout)
{
    assert(s && s->tcp && handle==1 && timeout==100 && !s->cancel(s->user));
    assert(n>4 && osc_read_u32(data)==n-4);
    if(++sends==failed_send)return ESP_FAIL;
    assert(tx_count<256 && n<=sizeof(packets[0].data));
    packets[tx_count].time=now_ms;packets[tx_count].size=n;memcpy(packets[tx_count++].data,data,n);
    if(s->query) {
        size_t bytes;
        s->reply_offset=0;
        assert(solar_os_osc_query_packet((const uint8_t *)data+4,n-4,
            s->reply+4,sizeof(s->reply)-4,&bytes)==ESP_OK);
        osc_write_u32(s->reply,(uint32_t)bytes);s->reply_len=bytes+4;
    }
    now_ms+=send_delay;return ESP_OK;
}
esp_err_t solar_os_net_session_udp_receive(solar_os_net_session_t *s,uint32_t handle,void *buffer,size_t bytes,
                                           uint32_t timeout,solar_os_net_receive_result_t *result)
{
    assert(s && s->query && !s->tcp && handle==1);
    *result=(solar_os_net_receive_result_t){0};
    if(!s->reply_len) {now_ms+=timeout;result->timed_out=true;return ESP_OK;}
    assert(bytes>=s->reply_len);
    memcpy(buffer,s->reply,s->reply_len);result->data_len=s->reply_len;s->reply_len=0;
    strcpy(result->address,"127.0.0.1");result->port=9000;return ESP_OK;
}
esp_err_t solar_os_net_session_tcp_receive(solar_os_net_session_t *s,uint32_t handle,void *buffer,size_t bytes,
                                           uint32_t timeout,solar_os_net_receive_result_t *result)
{
    assert(s && s->query && s->tcp && handle==1);
    *result=(solar_os_net_receive_result_t){0};
    size_t remaining=s->reply_len-s->reply_offset;
    if(!remaining) {now_ms+=timeout;result->timed_out=true;return ESP_OK;}
    size_t count=bytes<remaining?bytes:remaining;
    if(count>3)count=3; /* Split both the header and message body. */
    memcpy(buffer,s->reply+s->reply_offset,count);s->reply_offset+=count;result->data_len=count;
    return ESP_OK;
}
void solar_os_net_session_destroy(solar_os_net_session_t *s) { if(s){destroyed++;free(s);} }
static void reset_send(void)
{ assert(sessions==destroyed);tx_count=sends=failed_send=send_delay=resolves=0;bad_resolve=bad_create=bad_open=port_input=drop_reply=false;cancel_at=disconnect_at=0;now_ms=100; }
static void send_tests(void)
{
 reset_send();assert(strstr(run("osc send bot:9000 /x 1 -0.5"),"sent 1 message"));
 const uint8_t expected[]={'/','x',0,0,',','f','f',0,0x3f,0x80,0,0,0xbf,0,0,0};
 assert(tx_count==1 && packets[0].size==sizeof(expected) && !memcmp(packets[0].data,expected,sizeof(expected)));
 reset_send();assert(strstr(run("osc send tcp://bot:9000 /x 1 -0.5"),"sent 1 message"));
 assert(tx_count==1 && packets[0].size==sizeof(expected)+4 &&
        osc_read_u32(packets[0].data)==sizeof(expected) &&
        !memcmp(packets[0].data+4,expected,sizeof(expected)));
 const char *bad[]={
  "osc send bot /x 0", "osc send bot:0 /x 0", "osc send :9000 /x 0", "osc send bot:65536 /x 0",
  "osc send bot:9000 x 0", "osc send bot:9000 /x nan", "osc send bot:9000 /x inf",
  "osc send bot:9000 /x 0 --duration 1", "osc send bot:9000 /x 0 --rate 0", "osc send bot:9000 /x 0 --rate 101",
  "osc send bot:9000 /x 0 --rate 1.5", "osc send bot:9000 /x 0 --rate 10 --rate 20",
  "osc send bot:9000 /x 0 --duration 1 --duration 2 --rate 20", "osc send bot:9000 /x 0 --duration 0 --rate 20",
  "osc send bot:9000 /x 0 --duration 86401 --rate 20", "osc send bot:9000 /x 0 --duration nan --rate 20",
  "osc send bot:9000 /x 0 --unknown", "osc send bot:9000 /x 1 2 3 4 5 6 7 8 9", "osc send bot:9000 /x --rate 20",
 };
 for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++){reset_send();assert(strstr(run(bad[i]),"osc send:"));assert(!tx_count && !resolves);}
 reset_send();run("osc send bot:9000 /x 1 2 3 4 5 6 7 8");assert(tx_count==1 && packets[0].size==48);
 reset_send();assert(strstr(run("osc send bot:9000 /x 0 0 --rate 20 --duration 1"),"sent 20 messages"));
 assert(tx_count==20 && packets[0].time==100 && packets[19].time==1050 && now_ms==1100);
 for(unsigned i=1;i<tx_count;i++)assert(packets[i].size==packets[0].size && !memcmp(packets[i].data,packets[0].data,packets[0].size));
 reset_send();send_delay=180;run("osc send bot:9000 /x --duration 1 0 --rate 20");
 assert(tx_count==5);for(unsigned i=1;i<tx_count;i++)assert(packets[i].time-packets[i-1].time==200);
 for(unsigned k=0;k<3;k++){
  reset_send();port_input=k==1;cancel_key=k==0?3:k==1?27:SOLAR_OS_KEY_APP_EXIT;cancel_at=225;
  assert(strstr(run("osc send bot:9000 /x 0 --rate 20"),"cancelled"));assert(tx_count==3 && now_ms<250);
 }
 reset_send();port_input=true;disconnect_at=225;run("osc send bot:9000 /x 0 --rate 20");assert(tx_count==3 && now_ms<250);
 reset_send();bad_resolve=true;assert(strstr(run("osc send missing:9000 /x 0"),"resolve host"));assert(!tx_count && sessions==destroyed);
 reset_send();bad_create=true;assert(strstr(run("osc send bot:9000 /x 0"),"create UDP session"));
 reset_send();bad_open=true;assert(strstr(run("osc send bot:9000 /x 0"),"open UDP socket"));assert(sessions==destroyed);
 reset_send();failed_send=3;assert(strstr(run("osc send bot:9000 /x 0 --rate 20 --duration 1"),"send UDP message"));assert(tx_count==2 && sessions==destroyed);
 puts("OSC send: multi-value bytes, validation, cadence, skipped periods, cancellation, disconnect and cleanup passed");
}

static void query_shell_tests(void)
{
    solar_os_stream_driver_t driver=sink_driver(0);
    assert(solar_os_stream_register(&driver)==ESP_OK);
    const solar_os_parameter_definition_t definition={
        .name="gain",.label="Gain",.unit="dB",.minimum=0,.maximum=10,.step=.5,
        .get=test_get,.set=test_set,
    };
    solar_os_parameter_registration_t registration=SOLAR_OS_PARAMETER_REGISTRATION_INIT;
    assert(solar_os_parameters_register("test",&definition,1,&registration)==ESP_OK);
    reset_send();
    assert(strstr(run("osc query bot:9000 node"),"test-node  query-version=3 streams=1 parameters=1"));
    reset_send(); drop_reply=true;
    assert(strstr(run("osc query bot:9000 streams"),"linear  scalar sink  f32 m/s [-1..1]"));
    assert(tx_count==2 && sessions==destroyed);
    reset_send();
    assert(strstr(run("osc query tcp://bot:9000 streams linear"),"provider=test device="));
    reset_send();
    assert(strstr(run("osc query tcp://bot:9000 parameters"),"test.gain  0..10 dB step=0.5"));
    reset_send();
    assert(strstr(run("osc set bot:9000 test.gain 4.26"),"test.gain = 4.5"));
    reset_send();
    assert(strstr(run("osc get tcp://bot:9000 test.gain --normalized"),"test.gain = 0.450004"));
    assert(solar_os_parameter_claim("test.gain", "test-writer") == ESP_OK);
    reset_send();
    assert(strstr(run("osc set bot:9000 test.gain 8"),"osc set: error") && test_value == 4.5f);
    assert(solar_os_parameter_release("test.gain", "test-writer") == ESP_OK);
    reset_send(); drop_reply=true;
    assert(strstr(run("osc set bot:9000 test.gain 8"),"osc set: error") && tx_count == 1);
    reset_send();
    assert(strstr(run("osc bind gain parameter test.gain /gain"),"binding gain created"));
    reset_send();
    assert(strstr(run("osc query bot:9000 bindings gain"),"gain  parameter test.gain -> /gain"));
    assert(strstr(run("osc clear"),"bindings cleared"));
    reset_send();
    const unsigned before=sessions;
    assert(!mock_job_running);
    assert(strstr(run("osc subscribe bot:9000 parameter test.gain /gain rate=2"),"OSC subscription 42 active remote-id=7"));
    assert(mock_job_running && mock_job_starts == 1);
    assert(mock_subscription.id==42 && mock_subscription.config.interval_ms==500 &&
        mock_subscription.config.kind==SOLAR_OS_OSC_REMOTE_PARAMETER && !mock_subscription.config.tcp &&
        !strcmp(mock_subscription.config.source,"test.gain") && !strcmp(mock_subscription.config.address,"/gain"));
    assert(sessions==before && !tx_count);
    const char *bindings=run("osc bindings");
    assert(strstr(bindings,"subscription 42: receive parameter test.gain") && !strstr(bindings,"No OSC bindings"));
    assert(strstr(run("osc subscriptions"),"state=active remote-id=7"));
    assert(strstr(run("osc unsubscribe 42"),"removal requested"));
    assert(strstr(run("osc subscriptions"),"No OSC subscriptions"));
    mock_served=(solar_os_osc_served_info_t){.id=2,.ip="192.0.2.1",.port=9000,
        .source="test.gain",.address="/gain",.source_type=SOLAR_OS_OSC_SOURCE_PARAMETER,
        .interval_ms=500,.send_always=true,.source_available=true};
    bindings=run("osc bindings");
    assert(strstr(bindings,"served subscription 2: send parameter test.gain -> /gain") &&
        !strstr(bindings,"No OSC bindings"));
    assert(strstr(run("osc subscriptions"),"served subscription 2"));
    mock_served.id=0;
    assert(strstr(run("osc subscribe tcp://bot:9000 parameter test.gain /gain rate=2"),"OSC subscription 42 active"));
    assert(mock_subscription.config.tcp && sessions==before && mock_job_starts==1);
    assert(strstr(run("osc unsubscribe 42"),"removal requested"));
    mock_job_running=false;
    reset_send();
    assert(strstr(run("osc query bot:9000 parameters missing"),"entry not found"));
    reset_send();
    assert(strstr(run("osc query bot:9000 node bad"),"expected node"));
    assert(!tx_count);
    assert(solar_os_stream_unregister("linear")==ESP_OK);
    assert(solar_os_parameters_unregister(&registration)==ESP_OK);
    puts("OSC query shell: enumeration, named lookup, UDP retry and split TCP frames passed");
}
