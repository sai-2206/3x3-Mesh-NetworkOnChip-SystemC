// Evaluator demonstration. Model headers are unchanged.
// FIFO subclasses observe successful transport operations without changing timing.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <process.h>
#include <systemc>
#include <array>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>
#include "systemc_router.h"
#include "processing_element.h"

using namespace sc_core;
using namespace noc;
namespace {
constexpr unsigned PACKET_ID=66, SOURCE=6, DESTINATION=4, FLITS=4;
struct Event { sc_time time; std::string action; unsigned sequence; };
struct StateSample { sc_time time; unsigned router; long long occupancy,credits; };
std::string flit_label(unsigned seq) {
    return flit_type_to_string(seq==0?FlitType::HEAD:seq==3?FlitType::TAIL:FlitType::BODY)+
           "["+std::to_string(seq)+"]";
}
void print_event(sc_time time,const std::string& flit,const std::string& action) {
    const std::string timestamp="[t="+time.to_string()+"]";
    std::cout << std::left << std::setw(13) << timestamp << std::setw(12) << flit << action << '\n';
}
constexpr unsigned DETAIL_COLUMN=42;
void print_detail(sc_time time,const std::string& flit,const std::string& stage,const std::string& detail) {
    const std::string timestamp="[t="+time.to_string()+"]";
    std::cout << std::left << std::setw(13) << timestamp << std::setw(12) << flit
              << std::setw(17) << stage << detail << '\n';
}
void print_transport(sc_time time,unsigned sequence,const std::string& action) {
    std::string stage,detail;
    if(action.rfind("INJECT ",0)==0) {
        stage="PE -> FIFO"; detail=action.substr(7);
        const auto at=detail.find(" channel");
        if(at!=std::string::npos) detail.replace(at,8," transport FIFO");
    } else if(action.rfind("ACCEPT ",0)==0) {
        stage="FIFO -> STAGING"; detail=action.substr(7);
        const auto at=detail.find(" input staging");
        if(at!=std::string::npos) detail.replace(at,14," FIFO -> staging");
    } else if(action.rfind("LINK ",0)==0) { stage="LINK TRANSFER"; detail=action.substr(5); }
    else if(action.rfind("EJECT ",0)==0) { stage="ROUTER -> PE"; detail=action.substr(6); }
    else if(action.rfind("DELIVER ",0)==0) { stage="PE -> RX FIFO"; detail=action.substr(8); }
    else { stage="EVENT"; detail=action; }
    print_detail(time,flit_label(sequence),stage,detail);
}
class ObservedFIFO : public sc_fifo<Flit> {
public:
    std::function<void(const Flit&,bool)> observe;
    ObservedFIFO(const char* name,int depth):sc_fifo<Flit>(name,depth) {}
    bool nb_write(const Flit& flit) override {
        const bool accepted=sc_fifo<Flit>::nb_write(flit);
        if (accepted && observe) observe(flit,true);
        return accepted;
    }
    bool nb_read(Flit& flit) override {
        const bool accepted=sc_fifo<Flit>::nb_read(flit);
        if (accepted && observe) observe(flit,false);
        return accepted;
    }
};
Port opposite(Port port) {
    switch(port) {
        case Port::NORTH:return Port::SOUTH;
        case Port::SOUTH:return Port::NORTH;
        case Port::EAST:return Port::WEST;
        case Port::WEST:return Port::EAST;
        default:return Port::LOCAL;
    }
}
std::string candidates(const RoutingDecisionTrace& trace) {
    std::string text;
    for(unsigned p=0;p<5;++p) if(trace.legal_candidates[p]) {
        if(!text.empty()) text+=",";
        text+=port_to_string(static_cast<Port>(p));
    }
    return text;
}
void print_decision(sc_time observed,const RoutingDecisionTrace& decision,bool detailed=false) {
    const std::string movement="R"+std::to_string(decision.router_id)+" "+
                port_to_string(decision.input_port)+" -> "+port_to_string(decision.output_port);
    if(detailed) print_detail(observed,"HEAD[0]","ROUTE (sample)",movement);
    else print_event(observed,"HEAD[0]","SAMPLE COMMIT "+movement);
    const std::string indent(detailed?DETAIL_COLUMN:25,' ');
    std::cout << indent << "legal={" << candidates(decision) << "}; core_cycle=" << decision.cycle << '\n';
    std::cout << indent << "credits={";
    bool separator=false;
    for(unsigned p=0;p<5;++p) if(decision.legal_candidates[p]) {
        if(separator) std::cout << ',';
        std::cout << port_to_string(static_cast<Port>(p)) << ':' << decision.available_credits[p];
        separator=true;
    }
    std::cout << "}\n";
}
Flit make_packet_flit(unsigned seq) {
    return make_flit(seq==0?FlitType::HEAD:seq==3?FlitType::TAIL:FlitType::BODY,
        PACKET_ID,SOURCE,DESTINATION,seq,QoS::NORMAL,0xA5000000u|seq);
}
int demonstrate_fallback(RoutingMode mode) {
    std::cout << "\nCONTROLLED ROUTER-ONLY CREDIT EXPERIMENT\n"
              << "Separate from the full-mesh packet delivery above.\n";
    RouterCore router(6,mode);
    for(unsigned seq=0;seq<4;++seq) {
        Flit background=make_flit(seq==0?FlitType::HEAD:seq==3?FlitType::TAIL:FlitType::BODY,
            256,6,8,seq,QoS::NORMAL,0xB6000000u|seq);
        if(!router.offer_flit(Port::LOCAL,background)) return 1;
        router.tick();
        const auto moved=router.tick();
        if(!moved.output_valid[2]) return 1;
        std::cout << "  Background seq=" << seq << " -> EAST; available EAST credits="
                  << router.get_available_credits(Port::EAST) << '\n';
    }
    std::cout << "  Background TAIL released EAST reservation. Downstream dequeues are withheld.\n"
              << "  Target HEAD: R6 -> R4. EAST credits=0; SOUTH credits=4.\n";
    if(router.is_output_reserved(Port::EAST) || router.get_available_credits(Port::EAST)!=0 ||
       router.get_available_credits(Port::SOUTH)!=4 || !router.offer_flit(Port::LOCAL,make_packet_flit(0))) return 1;
    router.tick(); const auto result=router.tick();
    const bool okay=mode==RoutingMode::XY ? result.transfer_count==0 && router.get_fifo_occupancy(Port::LOCAL)==1
                                        : result.output_valid[3] && !result.output_valid[2];
    if(mode==RoutingMode::XY)
        std::cout << "  XY: EAST is the only legal output -> WAIT. HEAD remains queued; no credit.\n";
    else
        std::cout << "  West-First: legal outputs {EAST,SOUTH} -> SOUTH transfers the HEAD.\n"
                  << "  This verifies a legal credit-aware alternative, not end-to-end congested delivery.\n";
    std::cout << (okay && !router.get_protocol_error_count()?"[PASS] ":"[FAIL] ")
              << "Controlled credit experiment\n";
    return okay && !router.get_protocol_error_count()?0:1;
}
void explain_row(const std::string& label,const std::string& message) {
    std::istringstream words(message);
    std::string word,line;
    bool first=true;
    auto emit=[&] {
        std::cout << std::left << std::setw(23) << (first?label:"") << line << '\n';
        first=false; line.clear();
    };
    while(words>>word) {
        if(!line.empty() && line.size()+word.size()+1>56) emit();
        if(!line.empty()) line+=' ';
        line+=word;
    }
    if(!line.empty()) emit();
}
void explain_journey(bool xy,const std::vector<Event>& events,
                     const std::vector<std::pair<sc_time,RoutingDecisionTrace>>& decisions,
                     const std::vector<StateSample>& states) {
    auto time_of=[&](const std::string& action,unsigned seq) {
        for(const auto& event:events)
            if(event.action==action && event.sequence==seq) return event.time.to_string();
        throw std::runtime_error("Missing explanatory event: "+action);
    };
    auto heading=[](const std::string& title) {
        std::cout << '\n' << std::string(79,'=') << '\n' << title << '\n'
                  << std::string(79,'-') << '\n';
    };
    explain_row("HOW TO READ", "Read the numbered steps in order. Router sections overlap in simulation time: different flits can move at different routers together.");
    explain_row("MEASURED", "Channel-operation times, HEAD routing decisions, FIFO occupancy and credits come from this simulation.");
    explain_row("CODE EXPLANATION", "Request, arbitration, crossbar and reservation descriptions explain the unchanged RouterCore code. They are not separately timestamped probes or one clock cycle per row.");
    heading("STEP 1 - PREPARE THE PACKET AND INJECT IT FROM PE6");
    explain_row("Packet generation", "The testbench creates packet 66 for PE4 and queues HEAD, BODY, BODY, TAIL for PE6. This demonstration does not use random traffic.");
    explain_row("PE injection", "PE6 uses injection credits to write each flit into the transport FIFO connected to R6 LOCAL input.");
    std::cout << std::left << std::setw(14) << "FLIT" << std::setw(18) << "PE6 WRITES FIFO" << "NEXT BUFFER\n";
    for(unsigned seq=0;seq<4;++seq)
        std::cout << std::setw(14) << flit_label(seq) << std::setw(18)
                  << time_of("INJECT PE6 -> R6 LOCAL channel",seq) << "R6 LOCAL transport FIFO\n";
    const std::array<unsigned,3> ids={6,7,4};
    const std::array<std::string,3> inputs={"LOCAL","WEST","NORTH"},outputs={"EAST","SOUTH","LOCAL"};
    const std::array<std::string,3> sends={"LINK R6 EAST -> R7 WEST","LINK R7 SOUTH -> R4 NORTH","EJECT R4 LOCAL -> PE4"};
    for(unsigned hop=0;hop<3;++hop) {
        const unsigned id=ids[hop];
        const std::string router="R"+std::to_string(id),input=inputs[hop],output=outputs[hop];
        const RoutingDecisionTrace* trace=nullptr;
        for(const auto& item:decisions) if(item.second.router_id==id) trace=&item.second;
        if(!trace) throw std::runtime_error("Missing HEAD decision for "+router);
        heading("STEP "+std::to_string(hop+2)+" - "+router+": "+input+" INPUT -> "+output+" OUTPUT");
        explain_row("1. Input buffering", "HEAD is read from the transport FIFO into wrapper staging at "+time_of("ACCEPT "+router+" "+input+" input staging",0)+". It then enters the router core input FIFO.");
        for(const auto& state:states) if(state.router==id && state.occupancy>0) {
            explain_row("   FIFO observation", "At "+state.time.to_string()+", the "+input+" core FIFO contains "+std::to_string(state.occupancy)+"/4 flits."); break;
        }
        explain_row("2. HEAD routing",hop==0?(xy?"R6=(0,2), R4=(1,1). XY first changes X: EAST takes the packet toward X=1.":"R6=(0,2), R4=(1,1). West-First permits EAST and SOUTH here. Both have 4 credits; the tie priority selects EAST."):
                    hop==1?"R7=(1,2) already has destination X=1. Move SOUTH to reach destination Y=1.":"R4 is the destination router. Select LOCAL to reach PE4.");
        explain_row("   Saved decision", "Legal outputs={"+candidates(*trace)+"}; chosen="+output+"; available chosen-output credits="+std::to_string(trace->available_credits[static_cast<unsigned>(trace->output_port)])+".");
        explain_row("3. Eligibility", "For HEAD, the output reservation must be free and downstream credit must be available. These checks allow a request in this run.");
        explain_row("4. Router request", input+" input requests "+output+" output. PE packet generation and this internal router request are different operations.");
        explain_row("5. Arbitration", "The "+output+" output arbiter selects "+input+" input. This demonstration has one packet, so there is no competing input request.");
        explain_row("6. Crossbar", "The crossbar connects "+input+" input to "+output+" output and transfers HEAD inside the router core.");
        explain_row("7. HEAD commit", "Pop HEAD from the input FIFO, spend one downstream credit, and reserve "+output+" for this packet. Freeing the input slot also notifies the upstream sender through the credit-return path.");
        explain_row("8. Output channel", "The wrapper later writes HEAD into the output transport FIFO at "+time_of(sends[hop],0)+". This is the measured channel transfer, after the internal crossbar transfer.");
        explain_row("9. BODY and TAIL", "BODY[1], BODY[2] and TAIL[3] use the existing reservation. Each still needs credit, an arbiter grant and crossbar transfer. No fresh HEAD route is computed for them.");
        explain_row("   Release", "TAIL releases this router's output reservation when its core transfer commits. It need not have reached PE4 yet.");
        std::cout << '\n' << std::left << std::setw(14) << "FLIT" << std::setw(24) << "FIFO -> INPUT STAGING" << "OUTPUT CHANNEL WRITE\n";
        for(unsigned seq=0;seq<4;++seq)
            std::cout << std::setw(14) << flit_label(seq) << std::setw(24)
                      << time_of("ACCEPT "+router+" "+input+" input staging",seq)
                      << time_of(sends[hop],seq) << '\n';
        explain_row("Read this table", "The left time is wrapper input acceptance; the right time is output-channel transmission. Internal FIFO and crossbar actions occur between them.");
    }
    heading("STEP 5 - PE4 RECEIVES THE COMPLETE PACKET");
    explain_row("Destination PE", "PE4 reads its incoming router channel and writes each flit into the external receive FIFO. That successful write is delivery in this testbench.");
    for(unsigned seq=0;seq<4;++seq)
        explain_row(flit_label(seq), "Delivered to PE4 receive FIFO at "+time_of("DELIVER PE4 -> receive FIFO",seq)+".");
    heading("STEP 6 - CREDIT BOOKKEEPING FINISHES AFTER DELIVERY");
    explain_row("Credit manager", "A credit is permission to send into a downstream buffer slot. Sending spends one; downstream removal returns one through registered stages. Credits and reservations are controls, not extra places a flit visits.");
    std::cout << std::left << std::setw(18) << "OUTPUT" << std::setw(22) << "FIRST 0/4 SAMPLE" << "RESTORED 4/4 SAMPLE\n";
    for(unsigned hop=0;hop<3;++hop) {
        std::string zero,full;
        for(const auto& state:states) if(state.router==ids[hop]) {
            if(zero.empty() && state.credits==0) zero=state.time.to_string();
            if(!zero.empty() && state.credits==4) {full=state.time.to_string();break;}
        }
        if(zero.empty() || full.empty()) throw std::runtime_error("Missing credit recovery samples");
        std::cout << std::setw(18) << ("R"+std::to_string(ids[hop])+" "+outputs[hop]) << std::setw(22) << zero << full << '\n';
    }
    explain_row("Packet latency", "Measured from HEAD injection to TAIL delivery, divided by the 10 ns clock period. The later credit-recovery samples do not extend packet latency. See the measured summary below.");
    std::cout << '\n';
}
void print_flow(bool xy,const std::vector<Event>& events,
                const std::vector<std::pair<sc_time,RoutingDecisionTrace>>& decisions,
                const std::vector<StateSample>& states) {
    struct Row { sc_time time; std::string flit,state,detail; };
    std::vector<Row> rows;
    auto add=[&](sc_time time,unsigned seq,const std::string& state,const std::string& detail) {
        rows.push_back({time,flit_label(seq),state,detail});
    };
    const std::array<unsigned,3> ids={6,7,4};
    const std::array<std::string,3> inputs={"LOCAL","WEST","NORTH"},outputs={"EAST","SOUTH","LOCAL"};
    const std::array<std::string,3> sends={"LINK R6 EAST -> R7 WEST","LINK R7 SOUTH -> R4 NORTH","EJECT R4 LOCAL -> PE4"};
    // In this unblocked wrapper, a core result is queued and flushed on
    // the following positive edge. Validate that reconstruction against
    // the saved HEAD trace and the post-edge credit state for every flit.
    for(unsigned hop=0;hop<3;++hop) {
        const std::string r="R"+std::to_string(ids[hop]),in=inputs[hop],out=outputs[hop];
        for(unsigned seq=0;seq<4;++seq) {
            const Event* send=nullptr;
            for(const auto& e:events) if(e.action==sends[hop] && e.sequence==seq) send=&e;
            if(!send) throw std::runtime_error("Missing flow transfer");
            const sc_time core_time=send->time-sc_time(10,SC_NS);
            bool credit_matches=false;
            for(const auto& s:states)
                if(s.router==ids[hop] && s.time==core_time+sc_time(5,SC_NS) && s.credits==3-seq)
                    credit_matches=true;
            if(!credit_matches) throw std::runtime_error("Flow reconstruction credit mismatch");
            if(seq==0) {
                const RoutingDecisionTrace* trace=nullptr;
                for(const auto& d:decisions)
                    if(d.second.router_id==ids[hop] && d.first==core_time+sc_time(5,SC_NS)) trace=&d.second;
                if(!trace) throw std::runtime_error("Flow reconstruction HEAD trace mismatch");
                const std::string why=hop==0?(xy?"X first":"EAST/SOUTH=4 credits; EAST wins tie"):
                                      hop==1?"X matches; change Y":"destination reached";
                add(core_time,seq,"Routing*",r+": choose "+out+" ("+why+")");
                add(core_time,seq,"Permission check*",r+": "+out+" free; 4 credits -> allowed");
            } else {
                add(core_time,seq,"Follow reservation*",r+": use "+out+" reserved by HEAD; no new route");
                add(core_time,seq,"Permission check*",r+": "+out+" has "+std::to_string(4-seq)+" credits -> allowed");
            }
            add(core_time,seq,"Request output*",r+": "+in+" input requests "+out+" output");
            add(core_time,seq,"Arbitration*",r+": "+out+" arbiter grants "+in+" input");
            add(core_time,seq,"Crossbar transfer*",r+": "+in+" FIFO -> "+out+" output staging; pop FIFO");
            if(seq==0) add(core_time,seq,"Reserve output*",r+": lock "+out+" to packet 66 until TAIL crosses");
            add(core_time,seq,"Spend credit*",r+": "+out+" credits "+std::to_string(4-seq)+" -> "+std::to_string(3-seq));
            add(core_time,seq,"Return input slot*",r+": queue one credit return to upstream sender");
            if(seq==3) add(core_time,seq,"Release output*",r+": TAIL frees "+out+" reservation");
        }
    }
    // Put measured transport operations before the corresponding inferred
    // core work on the same edge; within-edge cross-module order is immaterial.
    std::vector<Row> transport;
    for(const auto& e:events) {
        std::string state,detail;
        if(e.action.rfind("INJECT ",0)==0) {state="PE injection";detail="PE6 -> R6 LOCAL transport FIFO";}
        else if(e.action.rfind("ACCEPT ",0)==0) {state="Input buffering";detail=e.action.substr(7); const auto at=detail.find(" input staging");if(at!=std::string::npos) detail.replace(at,14," transport FIFO -> staging");}
        else if(e.action.rfind("LINK ",0)==0) {state="Send to next router";detail=e.action.substr(5);}
        else if(e.action.rfind("EJECT ",0)==0) {state="Send to PE4";detail="R4 LOCAL -> PE4 input channel";}
        else {state="Packet delivery";detail="PE4 -> receive FIFO";}
        transport.push_back({e.time,flit_label(e.sequence),state,detail});
        if(e.action.rfind("ACCEPT ",0)==0) {
            const auto name=e.action.substr(7,e.action.find(" input staging")-7);
            transport.push_back({e.time,flit_label(e.sequence),"Enter router FIFO*",name+": staging -> core input FIFO"});
        }
    }
    transport.insert(transport.end(),rows.begin(),rows.end()); rows.swap(transport);
    for(unsigned hop=0;hop<3;++hop) {
        long long previous=4;
        for(const auto& s:states) if(s.router==ids[hop]) {
            if(s.credits>previous) rows.push_back({s.time,"--","Sending permission","R"+std::to_string(ids[hop])+" "+outputs[hop]+": returned credits now available="+std::to_string(s.credits)+"/4"});
            previous=s.credits;
        }
    }
    std::stable_sort(rows.begin(),rows.end(),[](const Row& a,const Row& b){return a.time<b.time;});
    std::cout << "\nFLOW VIEW: read downward in simulation-time order.\n"
              << "* = internal action reconstructed from unchanged code, not a separate probe.\n"
              << "Internal times are checked against HEAD traces and per-flit credit changes.\n"
              << "Rows at the same time share a clock edge; each row is not an extra cycle.\n"
              << "Sending permission rows show credit recovery at the observation time.\n\n"
              << std::left << std::setw(13) << "TIME" << std::setw(12) << "FLIT"
              << std::setw(23) << "STATE" << "DETAILS\n" << std::string(112,'-') << '\n';
    for(const auto& row:rows) {
        const std::string time="[t="+row.time.to_string()+"]";
        std::cout << std::left << std::setw(13) << time << std::setw(12) << row.flit
                  << std::setw(23) << row.state << row.detail << '\n';
    }
    std::cout << '\n';
}
void export_mechanisms(bool xy,const std::vector<Event>& events,
                       const std::vector<std::pair<sc_time,RoutingDecisionTrace>>& decisions,
                       const std::vector<StateSample>& states) {
    struct Signal {
        std::string scope,name; unsigned width;
        std::array<int,201> values;
    };
    std::vector<Signal> signals;
    auto signal=[&](const std::string& scope,const std::string& name,unsigned width,int initial) {
        Signal s{scope,name,width,{}};s.values.fill(initial);
        signals.push_back(s);return signals.size()-1;
    };
    auto hold=[&](std::size_t id,unsigned ns,int value) {
        if(ns>200) throw std::runtime_error("Mechanism trace exceeds time window");
        for(unsigned t=ns;t<=200;++t) signals[id].values[t]=value;
    };
    auto pulse=[&](std::size_t id,unsigned ns) {signals[id].values.at(ns)=1;};
    auto ns_of=[](sc_time time){return static_cast<unsigned>(time/sc_time(1,SC_NS));};
    const auto clock=signal("","clk",1,0),reset=signal("","reset",1,0);
    signal("","routing_mode_0XY_1WestFirst",1,xy?0:1);
    for(unsigned t=0;t<=200;++t) {
        signals[clock].values[t]=t%10<5?1:0;
        signals[reset].values[t]=t<30?1:0;
    }
    const std::array<unsigned,3> routers={6,7,4};
    const std::array<std::string,3> inputs={"LOCAL","WEST","NORTH"};
    const std::array<std::string,3> outputs={"EAST","SOUTH","LOCAL"};
    const std::array<std::string,3> sends={"LINK R6 EAST -> R7 WEST","LINK R7 SOUTH -> R4 NORTH","EJECT R4 LOCAL -> PE4"};
    for(unsigned hop=0;hop<3;++hop) {
        const std::string scope="r"+std::to_string(routers[hop]);
        const auto input_read=signal(scope,"observed_input_FIFO_to_staging",1,0);
        const auto input_seq=signal(scope,"observed_input_sequence",2,-1);
        const auto input_type=signal(scope,"observed_input_type_0HEAD_1BODY_2TAIL",2,-1);
        const auto fifo=signal(scope,"sampled_"+inputs[hop]+"_FIFO_occupancy",3,-1);
        const auto credit=signal(scope,"sampled_"+outputs[hop]+"_credits",3,-1);
        const auto returned=signal(scope,"sampled_returned_credit_available",1,0);
        const auto head_sample=signal(scope,"sampled_HEAD_route_commit",1,0);
        const auto direction=signal(scope,"sampled_output_0L_1N_2E_3S_4W",3,-1);
        const auto legal=signal(scope,"sampled_legal_mask_1L_2N_4E_8S_16W",5,-1);
        const auto enter=signal(scope,"inferred_enter_core_FIFO",1,0);
        const auto route=signal(scope,"inferred_HEAD_routing",1,0);
        const auto request=signal(scope,"inferred_output_request",1,0);
        const auto grant=signal(scope,"inferred_arbiter_grant",1,0);
        const auto crossbar=signal(scope,"inferred_crossbar_transfer",1,0);
        const auto core_seq=signal(scope,"inferred_crossbar_sequence",2,-1);
        const auto core_type=signal(scope,"inferred_crossbar_type_0HEAD_1BODY_2TAIL",2,-1);
        const auto reserve=signal(scope,"inferred_output_reserved",1,0);
        const auto acquire=signal(scope,"inferred_HEAD_acquires_reservation",1,0);
        const auto release=signal(scope,"inferred_TAIL_releases_reservation",1,0);
        const auto spend=signal(scope,"inferred_spend_downstream_credit",1,0);
        const auto upstream=signal(scope,"inferred_return_upstream_credit_queued",1,0);
        const auto transmit=signal(scope,"observed_"+outputs[hop]+"_channel_write",1,0);
        const auto transmit_seq=signal(scope,"observed_output_sequence",2,-1);
        long long previous=-1;
        for(const auto& s:states) if(s.router==routers[hop]) {
            const auto t=ns_of(s.time);
            hold(fifo,t,static_cast<int>(s.occupancy));hold(credit,t,static_cast<int>(s.credits));
            if(previous>=0 && s.credits>previous) pulse(returned,t);
            previous=s.credits;
        }
        for(const auto& d:decisions) if(d.second.router_id==routers[hop]) {
            const auto t=ns_of(d.first);pulse(head_sample,t);
            hold(direction,t,static_cast<int>(d.second.output_port));
            unsigned mask=0;for(unsigned p=0;p<5;++p) if(d.second.legal_candidates[p]) mask|=1u<<p;
            hold(legal,t,static_cast<int>(mask));
        }
        for(unsigned seq=0;seq<4;++seq) {
            const Event* send=nullptr;const Event* accept=nullptr;
            for(const auto& e:events) if(e.sequence==seq) {
                if(e.action==sends[hop]) send=&e;
                if(e.action=="ACCEPT R"+std::to_string(routers[hop])+" "+inputs[hop]+" input staging") accept=&e;
            }
            if(!send || !accept) throw std::runtime_error("Missing mechanism channel event");
            const unsigned sent=ns_of(send->time),accepted=ns_of(accept->time),core=sent-10;
            bool credit_checked=false,head_checked=seq!=0;
            for(const auto& s:states)
                if(s.router==routers[hop] && ns_of(s.time)==core+5 && s.credits==3-seq) credit_checked=true;
            for(const auto& d:decisions)
                if(d.second.router_id==routers[hop] && ns_of(d.first)==core+5) head_checked=true;
            if(!credit_checked || !head_checked || accepted+10!=core)
                throw std::runtime_error("Unblocked mechanism timing reconstruction failed");
            const int type=seq==0?0:seq==3?2:1;
            pulse(input_read,accepted);hold(input_seq,accepted,seq);hold(input_type,accepted,type);
            pulse(enter,accepted);
            for(auto id:{request,grant,crossbar,spend,upstream}) pulse(id,core);
            hold(core_seq,core,seq);hold(core_type,core,type);
            if(seq==0) {pulse(route,core);pulse(acquire,core);hold(reserve,core,1);}
            if(seq==3) {pulse(release,core);hold(reserve,core,0);}
            pulse(transmit,sent);hold(transmit_seq,sent,seq);
        }
    }
    const auto injection=signal("pe","observed_PE6_injection",1,0);
    const auto inject_seq=signal("pe","observed_PE6_sequence",2,-1);
    const auto delivery=signal("pe","observed_PE4_delivery",1,0);
    const auto deliver_seq=signal("pe","observed_PE4_sequence",2,-1);
    for(const auto& e:events) {
        if(e.action=="INJECT PE6 -> R6 LOCAL channel") {pulse(injection,ns_of(e.time));hold(inject_seq,ns_of(e.time),e.sequence);}
        if(e.action=="DELIVER PE4 -> receive FIFO") {pulse(delivery,ns_of(e.time));hold(deliver_seq,ns_of(e.time),e.sequence);}
    }
    const std::string base="results/waveforms/packet_r6_r4_"+std::string(xy?"xy":"west_first")+"_mechanisms";
    std::ofstream vcd(base+".vcd");
    vcd << "$version Observed, sampled and explicitly inferred packet mechanisms $end\n"
        << "$comment inferred signals are code-based reconstructions, not internal hardware probes; pulses mark events for 1 ns $end\n"
        << "$timescale 1 ns $end\n$scope module packet $end\n";
    std::string active_scope;
    for(std::size_t i=0;i<signals.size();++i) {
        const auto& s=signals[i];
        if(s.scope!=active_scope) {
            if(!active_scope.empty()) vcd << "$upscope $end\n";
            if(!s.scope.empty()) vcd << "$scope module " << s.scope << " $end\n";
            active_scope=s.scope;
        }
        vcd << "$var wire " << s.width << " s" << i << ' ' << s.name << " $end\n";
    }
    if(!active_scope.empty()) vcd << "$upscope $end\n";
    vcd << "$upscope $end\n$enddefinitions $end\n";
    for(unsigned t=0;t<=200;++t) {
        vcd << '#' << t << '\n';
        for(std::size_t i=0;i<signals.size();++i) {
            const auto& s=signals[i];const int value=s.values[t];
            if(t && value==s.values[t-1]) continue;
            if(s.width==1) vcd << (value<0?'x':value?'1':'0') << 's' << i << '\n';
            else {
                vcd << 'b';
                for(int bit=static_cast<int>(s.width)-1;bit>=0;--bit) vcd << (value<0?'x':(value&(1<<bit))?'1':'0');
                vcd << " s" << i << '\n';
            }
        }
    }
    vcd.close();if(!vcd) throw std::runtime_error("Cannot write mechanism VCD");
    // Main layout is an overview. Per-router layouts expose every mechanism.
    for(const std::string selection:{"overview","r6","r7","r4"}) {
        const std::string path=base+(selection=="overview"?"":"_"+selection)+".gtkw";
        std::ofstream layout(path);
        layout << "[size] 1500 950\n[timestart] 0\n[sst_width] 220\n[signals_width] 560\n";
        for(const auto& s:signals) {
            bool show=s.scope.empty() || s.scope=="pe" || s.scope==selection;
            if(selection=="overview" && s.scope!="pe" && !s.scope.empty())
                show=s.name.find("sampled_")==0 || s.name=="inferred_output_reserved" ||
                     s.name=="inferred_crossbar_transfer" || s.name=="inferred_arbiter_grant";
            if(!show) continue;
            layout << (s.width==1?"@28\n":"@22\n") << "packet.";
            if(!s.scope.empty()) layout << s.scope << '.';
            layout << s.name;
            if(s.width>1) layout << '[' << s.width-1 << ":0]";
            layout << '\n';
        }
        layout.close();if(!layout) throw std::runtime_error("Cannot write mechanism GTKWave layout");
    }
    std::cout << "[PASS] Exported " << signals.size() << " mechanism signals with overview and R6/R7/R4 layouts\n";
}
void export_packet_events(bool xy,const std::vector<Event>& events,
                          const std::vector<std::pair<sc_time,RoutingDecisionTrace>>& decisions,
                          const std::vector<StateSample>& states) {
    const std::string mode=xy?"xy":"west_first";
    std::filesystem::create_directories("results/analysis");
    std::filesystem::create_directories("results/waveforms");
    const std::array<std::string,5> actions={"INJECT PE6 -> R6 LOCAL channel","LINK R6 EAST -> R7 WEST",
        "LINK R7 SOUTH -> R4 NORTH","EJECT R4 LOCAL -> PE4","DELIVER PE4 -> receive FIFO"};
    std::ofstream csv("results/analysis/packet_r6_r4_"+mode+".csv");
    csv << "routing,packet_id,sequence,flit,stage,time_ns\n";
    std::array<std::array<unsigned,4>,5> times{};
    for(unsigned stage=0;stage<5;++stage) for(unsigned seq=0;seq<4;++seq) {
        bool found=false;
        for(const auto& e:events) if(e.action==actions[stage] && e.sequence==seq) {
            times[stage][seq]=static_cast<unsigned>(e.time/sc_time(1,SC_NS));found=true;
            csv << mode << ",66," << seq << ',' << flit_label(seq) << ',' << stage+1 << ',' << times[stage][seq] << '\n';
        }
        if(!found) throw std::runtime_error("Cannot export missing packet event");
    }
    csv.close(); if(!csv) throw std::runtime_error("Cannot write packet CSV");
    // Export only observed channel operations; no inferred internal actions.
    std::ofstream vcd("results/waveforms/packet_r6_r4_"+mode+".vcd");
    vcd << "$version Measured packet channel events $end\n$timescale 1 ns $end\n$scope module packet $end\n"
        << "$var wire 1 a clk $end\n$var wire 1 b reset $end\n";
    const std::array<std::string,5> names={"pe6_inject","r6_to_r7","r7_to_r4","r4_to_pe4","pe4_deliver"};
    for(unsigned stage=0;stage<5;++stage) {
        vcd << "$var wire 1 " << char('c'+2*stage) << ' ' << names[stage] << "_transfer $end\n"
            << "$var wire 2 " << char('d'+2*stage) << ' ' << names[stage] << "_sequence $end\n";
    }
    vcd << "$upscope $end\n$enddefinitions $end\n";
    std::array<unsigned,5> sequence{};
    for(unsigned ns=0;ns<=200;++ns) {
        vcd << '#' << ns << '\n' << (ns%10<5?'1':'0') << "a\n" << (ns<30?'1':'0') << "b\n";
        for(unsigned stage=0;stage<5;++stage) {
            bool transfer=false;
            for(unsigned seq=0;seq<4;++seq) if(times[stage][seq]==ns) {transfer=true;sequence[stage]=seq;}
            vcd << (transfer?'1':'0') << char('c'+2*stage) << '\n'
                << 'b' << ((sequence[stage]>>1)&1) << (sequence[stage]&1) << ' ' << char('d'+2*stage) << '\n';
        }
    }
    vcd.close(); if(!vcd) throw std::runtime_error("Cannot write packet VCD");
    std::ofstream layout("results/waveforms/packet_r6_r4_"+mode+".gtkw");
    layout << "[size] 1280 800\n[timestart] 0\n@28\npacket.clk\npacket.reset\n";
    for(const auto& name:names) layout << "@28\npacket." << name << "_transfer\n@22\npacket." << name << "_sequence[1:0]\n";
    layout.close();if(!layout) throw std::runtime_error("Cannot write packet layout");
    std::cout << "[PASS] Exported measured packet CSV and 12-signal VCD (" << mode << ")\n";
    export_mechanisms(xy,events,decisions,states);
}
int run_mesh(RoutingMode mode,bool compact,bool explained,bool flow) {
    const bool xy=mode==RoutingMode::XY;
    std::cout << "\n============================================================\n"
              << (xy?"XY":"WEST-FIRST") << " R6 -> R4 PACKET WALKTHROUGH\n"
              << "============================================================\n"
              << "R6=(0,2), R4=(1,1); displacement dx=+1, dy=-1.\n"
              << "Packet 66: HEAD[0], BODY[1], BODY[2], TAIL[3].\n"
              << "Clock 10 ns. No background traffic in this full-mesh experiment.\n"
              << (xy?"XY: finish horizontal displacement before vertical displacement.\n":
                     "West-First: obey legal turns, then use the highest-credit eligible output.\n"
                     "At R6, EAST and SOUTH are legal; equal credits use EAST tie priority.\n")
              << "LINK events below are successful FIFO-channel transfers.\n"
              << "Data path: PE -> transport FIFO -> staging -> core FIFO -> output.\n"
              << "SAMPLE observations are taken after clock activity.\n"
              << "They are not new pipeline stages or clock edges.\n\n";
    std::cout << "HEAD establishes the reservation; BODY follows it; TAIL releases it.\n";
    if(compact) std::cout << "Compact view: events grouped by stage; groups overlap in time.\n\n";
    else if(!explained && !flow) std::cout << "Detailed chronological view: all flits, buffers, routes and credits.\n"
                   << "PE -> FIFO writes the transport FIFO; FIFO -> STAGING reads it.\n"
                   << "CORE FIFO and CREDIT rows are sampled internal state, not transfers.\n\n"
                   << std::left << std::setw(13) << "TIME" << std::setw(12) << "FLIT"
                   << std::setw(17) << "STAGE / STATE" << "DETAILS\n";

    sc_clock clk("clk",10,SC_NS);
    sc_signal<bool> reset("reset");
    PacketLatencyMonitor latency;
    sc_vector<SystemCRouter> routers("routers");
    routers.init(9,[&](const char* name,std::size_t id){return new SystemCRouter(name,int(id),mode);});
    sc_vector<ProcessingElement> pes("pes");
    pes.init(9,[&](const char* name,std::size_t id){return new ProcessingElement(name,unsigned(id),&latency);});
    auto initialize=[](sc_vector<ObservedFIFO>& items,unsigned count,int depth) {
        items.init(count,[depth](const char* name,std::size_t){return new ObservedFIFO(name,depth);});
    };
    sc_vector<ObservedFIFO> traffic("traffic"),received("received"),pe_tx("pe_tx"),pe_rx("pe_rx"),links("links");
    initialize(traffic,9,16); initialize(received,9,16);
    initialize(pe_tx,9,4); initialize(pe_rx,9,4); initialize(links,45,4);
    sc_vector<sc_fifo<unsigned>> pe_tx_credits("pe_tx_credits"),pe_rx_credits("pe_rx_credits"),link_credits("link_credits");
    auto init_credits=[](sc_vector<sc_fifo<unsigned>>& items,unsigned count) {
        items.init(count,[](const char* name,std::size_t){return new sc_fifo<unsigned>(name,4);});
    };
    init_credits(pe_tx_credits,9); init_credits(pe_rx_credits,9); init_credits(link_credits,45);
    sc_vector<sc_fifo<Flit>> boundary_in("boundary_in",45),boundary_out("boundary_out",45);
    sc_vector<sc_fifo<unsigned>> boundary_credit_in("boundary_credit_in",45),boundary_credit_out("boundary_credit_out",45);

    std::vector<Event> events;
    std::vector<StateSample> states;
    std::vector<std::pair<sc_time,RoutingDecisionTrace>> decisions;
    std::map<std::string,std::array<unsigned,4>> stage_counts;
    auto attach=[&](ObservedFIFO& fifo,std::string write_label,std::string read_label) {
        fifo.observe=[&,write_label,read_label](const Flit& flit,bool write) {
            if(get_packet_id(flit)!=PACKET_ID) return;
            const std::string& action=write?write_label:read_label;
            if(action.empty()) return;
            const unsigned seq=get_sequence(flit);
            if(seq>=4) throw std::runtime_error("Unexpected flit sequence");
            ++stage_counts[action][seq];
            events.push_back({sc_time_stamp(),action,seq});
            if(!compact && !explained && !flow) print_transport(sc_time_stamp(),seq,action);
        };
    };
    for(unsigned id=0;id<9;++id) {
        routers[id].clk(clk); routers[id].reset(reset);
        pes[id].clk(clk); pes[id].reset(reset);
        pes[id].traffic_in(traffic[id]); pes[id].received_out(received[id]);
        pes[id].router_tx(pe_tx[id]); routers[id].in_flit[0](pe_tx[id]);
        routers[id].out_flit[0](pe_rx[id]); pes[id].router_rx(pe_rx[id]);
        routers[id].credit_out[0](pe_tx_credits[id]); pes[id].router_tx_credit(pe_tx_credits[id]);
        pes[id].router_rx_credit(pe_rx_credits[id]); routers[id].credit_in[0](pe_rx_credits[id]);
        attach(pe_tx[id],"INJECT PE"+std::to_string(id)+" -> R"+std::to_string(id)+" LOCAL channel",
               "ACCEPT R"+std::to_string(id)+" LOCAL input staging");
        attach(pe_rx[id],"EJECT R"+std::to_string(id)+" LOCAL -> PE"+std::to_string(id),"");
        attach(received[id],"DELIVER PE"+std::to_string(id)+" -> receive FIFO","");
        for(unsigned p=1;p<5;++p) {
            const Port port=static_cast<Port>(p);
            const int neighbor=get_neighbor(int(id),port);
            const unsigned index=id*5+p;
            if(neighbor<0) {
                routers[id].in_flit[p](boundary_in[index]); routers[id].out_flit[p](boundary_out[index]);
                routers[id].credit_in[p](boundary_credit_in[index]); routers[id].credit_out[p](boundary_credit_out[index]);
            } else {
                const unsigned incoming=static_cast<unsigned>(opposite(port));
                routers[id].out_flit[p](links[index]); routers[neighbor].in_flit[incoming](links[index]);
                routers[id].credit_in[p](link_credits[index]); routers[neighbor].credit_out[incoming](link_credits[index]);
                attach(links[index],"LINK R"+std::to_string(id)+" "+port_to_string(port)+" -> R"+std::to_string(neighbor)+" "+port_to_string(opposite(port)),
                       "ACCEPT R"+std::to_string(neighbor)+" "+port_to_string(opposite(port))+" input staging");
            }
        }
    }
    reset.write(true); sc_start(30,SC_NS); reset.write(false);
    for(unsigned seq=0;seq<4;++seq) if(!traffic[SOURCE].nb_write(make_packet_flit(seq))) return 1;
    std::array<std::size_t,9> trace_cursor{};
    std::array<std::array<long long,5>,9> last_credit{},last_occupancy{};
    for(auto& values:last_credit) values.fill(-1);
    for(auto& values:last_occupancy) values.fill(-1);
    std::vector<Flit> delivered;
    for(unsigned half_cycle=0;half_cycle<120;++half_cycle) {
        sc_start(5,SC_NS);
        for(unsigned id:{6u,7u,4u}) {
            const auto& trace=routers[id].get_routing_trace();
            while(trace_cursor[id]<trace.size()) {
                const auto& decision=trace[trace_cursor[id]++];
                if(decision.packet_id!=PACKET_ID) continue;
                decisions.push_back({sc_time_stamp(),decision});
                if(!compact && !explained && !flow) print_decision(sc_time_stamp(),decision,true);
            }
            const unsigned watched_output=id==6?2:id==7?3:0;
            const unsigned watched_input=id==6?0:id==7?4:1;
            const auto credit=static_cast<long long>(routers[id].get_available_credits(static_cast<Port>(watched_output)));
            const auto occupancy=static_cast<long long>(routers[id].get_fifo_occupancy(static_cast<Port>(watched_input)));
            if(last_credit[id][watched_output]!=credit || last_occupancy[id][watched_input]!=occupancy) {
                states.push_back({sc_time_stamp(),id,occupancy,credit});
                if(!compact && !explained && !flow) {
                    print_detail(sc_time_stamp(),"--","CORE FIFO sample","R"+std::to_string(id)+" "+
                        port_to_string(static_cast<Port>(watched_input))+" occupancy="+std::to_string(occupancy)+"/4");
                    print_detail(sc_time_stamp(),"--","CREDIT sample","R"+std::to_string(id)+" "+
                        port_to_string(static_cast<Port>(watched_output))+" available="+std::to_string(credit)+"/4");
                }
                last_credit[id][watched_output]=credit; last_occupancy[id][watched_input]=occupancy;
            }
        }
        Flit flit{};
        while(received[DESTINATION].nb_read(flit)) delivered.push_back(flit);
    }
    bool okay=delivered.size()==4;
    const std::vector<std::string> expected_stages={
        "INJECT PE6 -> R6 LOCAL channel","ACCEPT R6 LOCAL input staging",
        "LINK R6 EAST -> R7 WEST","ACCEPT R7 WEST input staging",
        "LINK R7 SOUTH -> R4 NORTH","ACCEPT R4 NORTH input staging",
        "EJECT R4 LOCAL -> PE4","DELIVER PE4 -> receive FIFO"};
    if(compact) {
        for(const std::string stage:{"INJECT","LINK R6","LINK R7","EJECT","DELIVER"}) {
            for(const auto& event:events) if(event.action.rfind(stage,0)==0)
                print_event(event.time,flit_label(event.sequence),event.action);
            std::cout << '\n';
        }
        std::cout << "HEAD ROUTING DECISIONS (sampled observations)\n";
        for(const auto& [time,decision]:decisions) print_decision(time,decision);
        std::cout << '\n';
    }
    if(explained) explain_journey(xy,events,decisions,states);
    if(flow) print_flow(xy,events,decisions,states);
    for(unsigned seq=0;seq<4;++seq) {
        std::size_t cursor=0;
        for(const auto& event:events) if(event.sequence==seq) {
            if(cursor>=expected_stages.size() || event.action!=expected_stages[cursor]) okay=false;
            ++cursor;
        }
        okay=okay && cursor==expected_stages.size();
        const Flit expected=make_packet_flit(seq);
        const bool intact=seq<delivered.size() && delivered[seq].lower==expected.lower && delivered[seq].upper==expected.upper;
        okay=okay && intact;
        std::cout << (intact?"[PASS] ":"[FAIL] ") << "seq=" << seq << " complete 72-bit encoding, payload, QoS and order\n";
    }
    for(unsigned id=0;id<9;++id) okay=okay && routers[id].get_protocol_error_count()==0 && pes[id].get_protocol_error_count()==0;
    const auto report=latency.get_report(10.0);
    okay=okay && report.passed && report.completed_samples==1;
    std::cout << "\nPER-FLIT TIMING SUMMARY (ns; successful channel operations)\n"
              << std::left << std::setw(12) << "FLIT" << std::setw(10) << "INJECT"
              << std::setw(10) << "R6 LINK" << std::setw(10) << "R7 LINK"
              << std::setw(10) << "EJECT" << std::setw(10) << "DELIVER" << '\n';
    for(unsigned seq=0;seq<4;++seq) {
        std::cout << std::left << std::setw(12) << flit_label(seq);
        for(const std::string stage:{"INJECT","LINK R6","LINK R7","EJECT","DELIVER"}) {
            std::string value="MISSING";
            for(const auto& event:events) if(event.sequence==seq && event.action.rfind(stage,0)==0) value=event.time.to_string();
            std::cout << std::setw(10) << value;
        }
        std::cout << '\n';
    }
    std::cout << "Received " << delivered.size() << "/4 flits; packet latency=" << report.average_cycles << " cycles.\n"
              << (okay?"[PASS] ":"[FAIL] ") << "Full-mesh packet path, delivery, integrity and protocol checks\n";
    if(okay) export_packet_events(xy,events,decisions,states);
    return (okay?0:1) | demonstrate_fallback(mode);
}
std::filesystem::path executable_path() {
    std::vector<wchar_t> buffer(32768);
    const auto size=GetModuleFileNameW(nullptr,buffer.data(),DWORD(buffer.size()));
    if(!size || size>=buffer.size()) throw std::runtime_error("Cannot locate demo executable");
    return std::filesystem::path(std::wstring(buffer.data(),size));
}
} // namespace

int sc_main(int argc,char** argv) {
    try {
        const auto exe=executable_path();
        std::filesystem::current_path(exe.parent_path().parent_path());
        std::string selected="both";
        bool compact=false,explained=false,flow=true,mode_selected=false,view_selected=false;
        for(int index=1;index<argc;++index) {
            const std::string arg=argv[index];
            if(!view_selected && (arg=="--compact" || arg=="--timeline" || arg=="--explain")) {
                compact=arg=="--compact"; explained=arg=="--explain"; flow=false; view_selected=true;
            }
            else if(!mode_selected && (arg=="both" || arg=="xy" || arg=="west_first")) {selected=arg;mode_selected=true;}
            else {std::cerr << "Usage: noc_packet_walkthrough_tb [both|xy|west_first] [--compact|--timeline|--explain]\n"; return 2;}
        }
        if(selected=="both") {
            int failed=0;
            for(const wchar_t* mode:{L"xy",L"west_first"}) {
                const auto result=!flow?
                    _wspawnl(_P_WAIT,exe.c_str(),L"noc_packet_walkthrough_tb",mode,compact?L"--compact":explained?L"--explain":L"--timeline",static_cast<wchar_t*>(nullptr)):
                    _wspawnl(_P_WAIT,exe.c_str(),L"noc_packet_walkthrough_tb",mode,static_cast<wchar_t*>(nullptr));
                if(result!=0) failed=1;
            }
            std::cout << "\nPACKET WALKTHROUGH OVERALL: " << (failed?"FAIL":"PASS") << '\n';
            return failed;
        }
        return run_mesh(selected=="xy"?RoutingMode::XY:RoutingMode::WEST_FIRST,compact,explained,flow);
    } catch(const std::exception& error) { std::cerr << "[FAIL] " << error.what() << '\n'; return 1; }
}
