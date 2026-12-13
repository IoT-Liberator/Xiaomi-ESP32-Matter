// Include after the current RVC station implementation.

Bytes make_request(unsigned n, unsigned k) {
  Bytes b{'R','V','C','4',uint8_t(n),uint8_t(k)};
  for(unsigned i=0;i<n+k;++i) b.push_back(uint8_t(48+i%10));
  uint32_t x=crc32(0, b.data(), b.size());
  for(unsigned j=0;j<4;++j) b.push_back(uint8_t(x>>(j*8)));
  return b;
}
void clear() {
  if_up=ip4_ready=open_ok=true; ip6_ready=false;
  setup.Clear(); station_read_ok=start_ok=true; local={}; radio={}; fifo.clear(); events.clear();
  chip::Server::GetInstance()={}; chip::DeviceLayer::ConnectivityMgr()={};
  station_write_ok=true; uart_busy=false; writes=starts=opens=0;
}
void stage() {
  clear(); local.enabled=true;
  fifo={1,2,3}; local.poll();
  assert(events.back()=="RVC-B9 uart_ready\n" && fifo.empty());
}
void wiped() {
  assert(local.used==0);
  for(auto b:local.bytes) assert(!b);
}
int main() {
  auto& s=chip::Server::GetInstance();
  Bytes biggest=make_request(32,64);
  for (size_t split=1; split<=biggest.size(); ++split) {
    stage();
    fifo=Bytes(biggest.begin(),biggest.begin()+split); local.poll();
    if (split<biggest.size()) {
      assert(!writes);
      fifo=Bytes(biggest.begin()+split,biggest.end()); local.poll();
    }
    assert(events.back()=="RVC-B9 uart_accepted\n");
    assert(writes==1 && starts==1 && !local.enabled);
    assert(std::equal(biggest.begin()+6,biggest.begin()+38,radio.sta.ssid));
    assert(std::equal(biggest.begin()+38,biggest.begin()+102,radio.sta.password));
    wiped();
    fifo=biggest; local.poll(); assert(writes==1);
    local.on_ip(); assert(!opens);
  }
  for(int mode=0;mode<6;++mode) {
    clear(); local.enabled=mode!=0;
    s.fabrics=mode==1; s.safe=mode!=2; local.session=mode==3; uart_busy=mode==4;
    chip::DeviceLayer::ConnectivityMgr().provisioned=mode==5;
    fifo=biggest; local.poll(); local.poll();
    assert(events.empty() && !writes && !starts); wiped();
  }
  for(int mode=0; mode<7; ++mode) {
    stage(); fifo=make_request(32,64);
    if(mode==0) fifo[0]^=1;
    if(mode==1) fifo=make_request(0,0);
    if(mode==2) fifo=make_request(33,8);
    if(mode==3) fifo=make_request(1,65);
    if(mode==4) fifo.back()^=1;
    if(mode==5) fifo.push_back(1);
    if(mode==6) fifo.resize(40);
    local.poll(); local.poll();
    assert(events.back()=="RVC-B9 uart_rejected\n" && local.enabled && !writes && !starts);
    wiped();
  }
  stage(); s.opened=false; fifo=make_request(1,0); local.poll();
  local.on_ip(); assert(!opens); local.on_link(true); assert(opens==1);
  local.on_ip(); assert(opens==1 && writes==1 && starts==1); wiped();
  stage(); s.opened=false; fifo=biggest; local.poll(); if_up=false;
  local.on_link(true); local.on_ip(); assert(!opens);
  if_up=true; ip4_ready=false;
  local.on_ip(); assert(!opens);
  ip6_ready=true; open_ok=false; local.on_ip(); assert(opens==1 && local.pending_window);
  open_ok=true; local.on_ip(); assert(opens==2 && !local.pending_window);
  stage(); s.opened=false; fifo=biggest; local.poll(); s.safe=false;
  local.on_link(true); assert(!opens && local.pending_window);
  s.safe=true; local.on_ip(); assert(opens==1 && !local.pending_window);
  stage(); s.opened=false; fifo=biggest; local.poll(); s.fabrics=true; local.on_ip(); assert(!opens);
  stage(); station_write_ok=false; fifo=biggest; local.poll();
  assert(writes==1 && !starts && events.back()=="RVC-B9 uart_rejected\n"); wiped();

  auto &kv=chip::DeviceLayer::PersistedStorage::KeyValueStoreMgr();
  assert(kv.data.empty());
  stage(); station_read_ok=false; fifo=biggest; local.poll();
  assert(!setup.Active() && local.enabled && !radio.sta.ssid[0]);
  stage(); start_ok=false; fifo=biggest; local.poll();
  assert(!setup.Active() && local.enabled && !radio.sta.ssid[0]);
  stage(); fifo=biggest; local.poll();
  assert(setup.Active() && kv.data.empty());
  assert(threeh_wifi_prepare_complete(1,1)==CHIP_ERROR_INCORRECT_STATE);
  ip4_ready=false; local.on_link(true);
  assert(threeh_wifi_prepare_complete(1,1)==CHIP_ERROR_INCORRECT_STATE);
  ip4_ready=true; local.on_ip();
  local.on_link(false);
  assert(threeh_wifi_prepare_complete(1,1)==CHIP_ERROR_INCORRECT_STATE);
  local.on_link(true); local.on_ip();
  radio.sta.ssid[0]^=1;
  assert(threeh_wifi_prepare_complete(1,1)==CHIP_ERROR_INCORRECT_STATE);
  radio.sta.ssid[0]^=1;
  assert(threeh_wifi_prepare_complete(1,1)==CHIP_NO_ERROR && kv.data.empty());
  assert(threeh_wifi_prepare_complete(2,1)==CHIP_ERROR_INCORRECT_STATE);
  kv.writable=false;
  assert(threeh_wifi_finalize()==STORAGE_FAILURE && setup.Active() && kv.data.empty());
  kv.writable=true;
  assert(threeh_wifi_prepare_complete(1,1)==CHIP_NO_ERROR);
  radio.sta.ssid[0]^=1;
  assert(threeh_wifi_finalize()==CHIP_ERROR_INTERNAL && kv.data.empty());
  radio.sta.ssid[0]^=1;
  assert(threeh_wifi_finalize()==CHIP_NO_ERROR && !setup.Active() && kv.data.size()==96);
  auto original=radio;
  clear();
  assert(restore_station() && !local.enabled && !memcmp(&original,&radio,sizeof(radio)));
  assert(threeh_wifi_prepare_complete(1,2)==CHIP_NO_ERROR);
  radio={};
  assert(threeh_wifi_finalize()==CHIP_NO_ERROR && kv.data.empty());
  clear();
  assert(restore_station() && local.enabled);
  std::puts("J1: 106 valid splits, 6 eligibility cases, 7 invalid frames, empty-STA rollback OK");
  std::puts("RVC events: early IP, IPv6-only, wrong interface, deferred DNS-SD, same-fabric reprepare OK");
  std::puts("RVC broker: association, address, link loss, CASE, storage error and restore OK");
}
