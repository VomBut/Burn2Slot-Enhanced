// SPDX-License-Identifier: GPL-3.0-or-later
// #250 standalone HOST; synthetic bytes, no file/device access.
// g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include tests/test_save_restore_progress.cpp -o /tmp/b2s-restore-progress && /tmp/b2s-restore-progress
#include "save_restore_progress.h"
#include <cstdlib>
#include <iostream>
#include <limits>
#include <type_traits>
#include <utility>

namespace m=b2se::save_restore_progress;
using m::Kind;using m::Status;using Bytes=std::vector<uint8_t>;
static size_t cases=0,checks=0;
static void check(bool ok,const char* why) {
    ++checks;if(!ok){std::cerr<<"FAIL case "<<cases<<", check "<<checks<<": "<<why<<'\n';std::exit(1);}
}
static Bytes pattern(size_t n) {
    Bytes b(n);for(size_t i=0;i<n;++i)b[i]=uint8_t((i*17)^(i>>8)^0x5a);return b;
}
struct Fixture {
    Bytes payload;
    m::Live live{{11,22,33},true};
    m::Evidence evidence{live.scope,true,true,0};
    explicit Fixture(size_t n=512):payload(pattern(n)){evidence.windowBytes=n;}
};
static void status(m::Progress& p,Status expected,size_t written,size_t verified) {
    auto r=p.result();
    if(r.status!=expected)std::cerr<<"expected status "<<int(expected)<<", got "<<int(r.status)<<'\n';
    check(r.status==expected,"status");
    check(r.written==written && r.verified==verified,"confirmed counters");
    check(r.verified<=r.written && r.written<=r.expected,"bounded counters");
}
using Trace=std::vector<m::Event>;
static Trace chunks(Kind k,const Bytes& b,size_t step) {
    Trace t;
    for(size_t i=0;i<b.size();) {
        const size_t n=std::min(step,b.size()-i);
        t.push_back({k,i,Bytes(b.begin()+i,b.begin()+i+n)});i+=n;
    }
    return t;
}
static Trace trace(const Fixture& f,size_t writeStep=127,size_t readStep=91) {
    auto t=chunks(Kind::WriteChunk,f.payload,writeStep);
    auto r=chunks(Kind::ReadChunk,f.payload,readStep);
    t.insert(t.end(),r.begin(),r.end());t.push_back({Kind::Finish,0,{}});return t;
}
static std::pair<size_t,size_t> prefix(m::Progress& p,const Fixture& f,const Trace& t,size_t end) {
    size_t w=0,r=0;
    for(size_t i=0;i<end;++i) {
        const auto& e=t[i];Status want=Status::Provisional;
        if(e.kind==Kind::WriteChunk) {w+=e.data.size();want=w==f.payload.size()?Status::Reading:Status::Writing;}
        if(e.kind==Kind::ReadChunk) {r+=e.data.size();want=r==f.payload.size()?Status::AwaitFinish:Status::Reading;}
        check(p.observe(f.live,e)==want,"valid prefix transition");
        status(p,want,w,r);
        auto res=p.result();check(res.scope.session==f.live.scope.session&&res.scope.generation==f.live.scope.generation&&res.scope.operation==f.live.scope.operation,"scope preserved");
    }
    return {w,r};
}
static void sticky(m::Progress& p,const Fixture& f,Status s,size_t w,size_t r) {
    check(p.observe(f.live,{Kind::Finish,0,{}})==s,"failure sticky on event");
    check(p.closeTrace(f.live)==s,"failure sticky on close");
    status(p,s,w,r);
}
static void positives() {
    for(size_t n:{size_t(1),size_t(256),size_t(512),size_t(8192),size_t(65536),m::MaxPayloadBytes}) {
        for(auto steps:{std::pair<size_t,size_t>{127,91},{1024,513},{n,n}}) {
            ++cases;Fixture f(n);m::Progress p(f.live,f.evidence,f.payload);auto t=trace(f,steps.first,steps.second);
            status(p,Status::Writing,0,0);check(p.result().expected==n,"exact expected size");
            prefix(p,f,t,t.size());
            status(p,Status::Provisional,n,n);
            check(p.closeTrace(f.live)==Status::VerifiedForReview,"close after complete trace");
            status(p,Status::VerifiedForReview,n,n);
        }
    }
    for(auto steps:{std::pair<size_t,size_t>{1,512},{512,1},{1,1}}) {
        ++cases;Fixture f;m::Progress p(f.live,f.evidence,f.payload);
        const auto t=trace(f,steps.first,steps.second);prefix(p,f,t,t.size());
        check(p.closeTrace(f.live)==Status::VerifiedForReview,"one-byte fragmentation");
    }
    ++cases;Fixture f;auto t=trace(f);m::Progress p(f.live,f.evidence,f.payload);
    Bytes other=f.payload;other[0]^=1;
    // Another object cannot alter the first one's separate result.
    m::Progress q(f.live,f.evidence,other);
    check(q.observe(f.live,t.front())==Status::Mismatch,"second expected data differs");
    prefix(p,f,t,t.size());check(p.closeTrace(f.live)==Status::VerifiedForReview,"independent result");
    status(q,Status::Mismatch,0,0);
    ++cases;Fixture snapshot;auto original=trace(snapshot);m::Progress retained(snapshot.live,snapshot.evidence,snapshot.payload);
    snapshot.payload[0]^=0xff; // size unchanged, input changed after start
    prefix(retained,snapshot,original,original.size());
    check(retained.closeTrace(snapshot.live)==Status::VerifiedForReview,"snapshot owns original bytes");
}
static void prerequisites() {
    Fixture f;
    auto bad=[&](m::Live l,m::Evidence e,const Bytes& b){
        ++cases;m::Progress p(l,e,b);status(p,Status::Blocked,0,0);sticky(p,f,Status::Blocked,0,0);
        check(p.result().expected==0,"blocked does not retain payload");
    };
    auto l=f.live;l.current=false;bad(l,f.evidence,f.payload);
    auto e=f.evidence;e.mappedPayload=false;bad(f.live,e,f.payload);
    e=f.evidence;e.oldCopyVerified=false;bad(f.live,e,f.payload);
    e=f.evidence;e.windowBytes=0;bad(f.live,e,f.payload);
    e=f.evidence;--e.windowBytes;bad(f.live,e,f.payload);
    e=f.evidence;++e.windowBytes;bad(f.live,e,f.payload);
    for(auto member:{&m::Scope::session,&m::Scope::generation,&m::Scope::operation}) {
        l=f.live;e=f.evidence;l.scope.*member=0;e.backupScope.*member=0;bad(l,e,f.payload);
        e=f.evidence;++(e.backupScope.*member);bad(f.live,e,f.payload);
        e=f.evidence;e.backupScope.*member=0;bad(f.live,e,f.payload);
    }
    e=f.evidence;e.windowBytes=0;bad(f.live,e,{});
    e=f.evidence;e.windowBytes=m::MaxPayloadBytes+1;bad(f.live,e,pattern(e.windowBytes));
    check(!std::is_copy_constructible<m::Progress>::value,"no copy/replay of state");
}
static void boundaries() {
    Fixture f;const auto t=trace(f);const size_t n=f.payload.size();
    for(size_t i=0;i<=t.size();++i) {
        for(auto k:{Kind::Cancel,Kind::Error,Kind::Stale,Kind::SaveInit,Kind::Clear,Kind::ReplaceBackup}) {
            ++cases;m::Progress p(f.live,f.evidence,f.payload);auto [w,r]=prefix(p,f,t,i);
            auto want=k==Kind::Cancel?Status::Cancelled:k==Kind::Error?Status::Error:k==Kind::Stale?Status::Stale:Status::Forbidden;
            check(p.observe(f.live,{k,0,{}})==want,"interruption or forbidden action at every boundary");sticky(p,f,want,w,r);
        }
        for(unsigned change=0;change<4;++change) {
            ++cases;m::Progress p(f.live,f.evidence,f.payload);auto [w,r]=prefix(p,f,t,i);auto l=f.live;
            if(change==0)l.current=false;
            if(change==1)++l.scope.session;
            if(change==2)++l.scope.generation;
            if(change==3)++l.scope.operation;
            check(p.observe(l,i<t.size()?t[i]:m::Event{Kind::Finish,0,{}})==Status::Stale,"live binding on every event");
            sticky(p,f,Status::Stale,w,r);
            ++cases;m::Progress q(f.live,f.evidence,f.payload);prefix(q,f,t,i);
            check(q.closeTrace(l)==Status::Stale,"live binding on trace close");sticky(q,f,Status::Stale,w,r);
        }
        ++cases;m::Progress p(f.live,f.evidence,f.payload);auto [w,r]=prefix(p,f,t,i);
        const Status want=i==t.size()?Status::VerifiedForReview:Status::Incomplete;
        check(p.closeTrace(f.live)==want,"incomplete trace never verifies");status(p,want,w,r);
        ++cases;m::Progress q(f.live,f.evidence,f.payload);prefix(q,f,t,i);
        const auto finish=i==t.size()?Status::Unexpected:i+1==t.size()?Status::Provisional:Status::Incomplete;
        check(q.observe(f.live,{Kind::Finish,0,{}})==finish,"early or duplicate finish");status(q,finish,w,r);
    }
    for(auto k:{Kind::Cancel,Kind::Error,Kind::Stale,Kind::SaveInit,Kind::Clear,Kind::ReplaceBackup,Kind::Finish,Kind::WriteChunk,Kind::ReadChunk,static_cast<Kind>(99)}) {
        ++cases;m::Progress p(f.live,f.evidence,f.payload);prefix(p,f,t,t.size());
        check(p.closeTrace(f.live)==Status::VerifiedForReview,"explicit close");
        auto want=k==Kind::Cancel?Status::Cancelled:k==Kind::Error?Status::Error:k==Kind::Stale?Status::Stale:
            (k==Kind::SaveInit||k==Kind::Clear||k==Kind::ReplaceBackup)?Status::Forbidden:Status::Unexpected;
        check(p.observe(f.live,{k,0,{}})==want,"late event revokes previous completion");sticky(p,f,want,n,n);
    }
    for(unsigned change=0;change<4;++change) {
        ++cases;m::Progress p(f.live,f.evidence,f.payload);prefix(p,f,t,t.size());
        check(p.closeTrace(f.live)==Status::VerifiedForReview,"explicit close");
        auto l=f.live;if(change==0)l.current=false;if(change==1)++l.scope.session;
        if(change==2)++l.scope.generation;
        if(change==3)++l.scope.operation;
        check(p.observe(l,{Kind::Finish,0,{}})==Status::Stale,"late live binding revokes result");
        sticky(p,f,Status::Stale,n,n);
        ++cases;m::Progress q(f.live,f.evidence,f.payload);prefix(q,f,t,t.size());
        q.closeTrace(f.live);
        check(q.closeTrace(l)==Status::Stale,"late close with stale scope");
        sticky(q,f,Status::Stale,n,n);
    }
    ++cases;m::Progress p(f.live,f.evidence,f.payload);prefix(p,f,t,t.size());p.closeTrace(f.live);
    check(p.closeTrace(f.live)==Status::Unexpected,"duplicate close");sticky(p,f,Status::Unexpected,n,n);
}
static void malformed() {
    Fixture f;const auto t=trace(f);
    for(size_t i=0;i<t.size()-1;++i) {
        auto bad=[&](m::Event e,Status want){
            ++cases;m::Progress p(f.live,f.evidence,f.payload);auto [w,r]=prefix(p,f,t,i);
            check(p.observe(f.live,e)==want,"bad chunk");sticky(p,f,want,w,r);
        };
        auto e=t[i];++e.offset;bad(e,Status::Unexpected);
        e=t[i];e.offset=std::numeric_limits<size_t>::max();bad(e,Status::Unexpected);
        e=t[i];e.data.clear();bad(e,Status::Unexpected);
        e=t[i];e.data.resize(f.payload.size()+1);bad(e,Status::Unexpected);
        e=t[i];e.kind=e.kind==Kind::WriteChunk?Kind::ReadChunk:Kind::WriteChunk;bad(e,Status::Unexpected);
        e=t[i];e.kind=static_cast<Kind>(99);bad(e,Status::Unexpected);
        e=t[i];e.data.back()^=1;bad(e,Status::Mismatch);
        if(i>0)bad(t[i-1],Status::Unexpected); // duplicate previous chunk
        if(i+1<t.size()-1)bad(t[i+1],Status::Unexpected); // skipped/reordered chunk
        else bad(t.back(),Status::Incomplete);
    }
    for(auto e:{m::Event{Kind::Finish,1,{}},m::Event{Kind::Finish,0,{1}}}) {
        ++cases;m::Progress p(f.live,f.evidence,f.payload);auto [w,r]=prefix(p,f,t,t.size()-1);
        check(p.observe(f.live,e)==Status::Incomplete,"malformed finish");sticky(p,f,Status::Incomplete,w,r);
    }
    for(size_t byte=0;byte<f.payload.size();++byte) {
        // Every single changed write byte and readback byte must fail;
        // the rejected chunk contributes zero confirmed bytes.
        for(auto k:{Kind::WriteChunk,Kind::ReadChunk}) {
            ++cases;m::Progress p(f.live,f.evidence,f.payload);
            size_t i=0;while(!(t[i].kind==k&&byte>=t[i].offset&&byte-t[i].offset<t[i].data.size()))++i;
            auto [w,r]=prefix(p,f,t,i);auto e=t[i];e.data[byte-e.offset]^=1;
            check(p.observe(f.live,e)==Status::Mismatch,"every byte compared");sticky(p,f,Status::Mismatch,w,r);
        }
    }
}
int main() {
    positives();prerequisites();boundaries();malformed();
    std::cout<<"PASS: "<<cases<<" restore progress cases / "<<checks<<" checks\n";
}
