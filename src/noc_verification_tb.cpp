// Consolidated verification cases. Headers are copied unchanged.
#include "arbiter.h"
#include "credit_manager.h"
#include "crossbar.h"
#include "flit.h"
#include "input_fifo.h"
#include "output_reservation.h"
#include "packet_scoreboard.h"
#include "processing_element.h"
#include "router.h"
#include "routing.h"
#include "systemc_mesh.h"
#include "systemc_noc.h"
#include "systemc_noc_traffic.h"
#include "systemc_router.h"
#include "systemc_traffic_generator.h"
#include "traffic_generator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <systemc>
#include <vector>

// Windows console runner: fresh process per independent SystemC scenario.
// No changes to the project headers are required.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <regex>
#include <sstream>
#include <string>
#include <vector>
#include <iostream>

namespace suite {
namespace fs = std::filesystem;
using Entry = std::function<int(int,char**)>;
struct Case { std::string name; Entry entry; };
struct Job { std::string name; fs::path exe; std::vector<std::string> args; };
struct Outcome { std::string name; int code; fs::path log; bool passed; };

fs::path executable_path() {
    std::vector<wchar_t> buffer(32768);
    const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size()));
    if (!n || n >= buffer.size()) throw std::runtime_error("Cannot locate executable");
    return fs::path(std::wstring(buffer.data(), n));
}
void prepare_directories() {
    fs::current_path(executable_path().parent_path().parent_path());
    fs::create_directories("results/logs");
    fs::create_directories("results/graphs");
    fs::create_directories("results/waveforms");
}
std::string read_text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read " + file.string());
    return std::string(std::istreambuf_iterator<char>(in), {});
}
std::wstring quote(const std::wstring& arg) {
    std::wstring out = L"\"";
    unsigned slashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') { ++slashes; continue; }
        if (ch == L'\"') { out.append(slashes*2+1,L'\\'); out += ch; }
        else { out.append(slashes,L'\\'); out += ch; }
        slashes = 0;
    }
    out.append(slashes*2,L'\\');
    return out + L"\"";
}
Outcome run(const Job& job) {
    const fs::path log = fs::path("results/logs") / (job.name + ".log");
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE output = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                               &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot create log");
    HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    std::wstring command = quote(job.exe.wstring());
    for (const auto& arg : job.args) command += L" " + quote(fs::path(arg).wstring());
    STARTUPINFOW si{};
    si.cb=sizeof(si); si.dwFlags=STARTF_USESTDHANDLES;
    si.hStdOutput=output; si.hStdError=output; si.hStdInput=input;
    PROCESS_INFORMATION pi{};
    BOOL started=CreateProcessW(job.exe.c_str(),command.data(),nullptr,nullptr,TRUE,
                               CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi);
    DWORD launch_error = started ? 0 : GetLastError();
    CloseHandle(output);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    DWORD code=127;
    if (started) {
        DWORD wait=WaitForSingleObject(pi.hProcess, std::find(job.args.begin(),job.args.end(),"--study")!=job.args.end()?600000:60000);
        if (wait!=WAIT_OBJECT_0) {
            TerminateProcess(pi.hProcess,124);
            WaitForSingleObject(pi.hProcess,5000);
        }
        GetExitCodeProcess(pi.hProcess,&code);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    } else {
        std::ofstream(log,std::ios::app) << "Launch failed; Windows error " << launch_error << '\n';
    }
    const std::string text=read_text(log);
    const bool failure_marker=text.find("[FAIL]")!=std::string::npos ||
        text.find("TEST: FAIL")!=std::string::npos ||
        text.find("TEST FAILED")!=std::string::npos ||
        text.find("Error: (E")!=std::string::npos;
    Outcome result{job.name,static_cast<int>(code),log,code==0 && !failure_marker};
    std::cout << (result.passed ? "[PASS] " : "[FAIL] ") << job.name
              << "  (exit " << result.code << ")\n";
    if (!result.passed) {
        std::istringstream stream(text);
        std::vector<std::string> tail;
        for (std::string line;std::getline(stream,line);) tail.push_back(line);
        for (std::size_t i=tail.size()>14?tail.size()-14:0;i<tail.size();++i)
            std::cout << "    " << tail[i] << '\n';
    }
    std::cout.flush();
    return result;
}
int dispatch(const std::vector<Case>& cases, const std::string& name, int argc, char** argv) {
    for (const auto& test : cases) if (test.name==name) {
        std::cout << "CASE: " << name << '\n';
        return test.entry(argc,argv);
    }
    std::cerr << "Unknown case: " << name << '\n';
    return 2;
}
std::string metric(const std::string& text,const std::string& expression) {
    std::smatch found;
    if (!std::regex_search(text,found,std::regex(expression)))
        throw std::runtime_error("Required result missing: " + expression);
    return found[1].str();
}
int summarize(const std::vector<Outcome>& results,const std::string& filename) {
    std::ofstream csv(fs::path("results")/filename);
    if (!csv) throw std::runtime_error("Cannot write suite summary");
    csv << "case,status,exit_code,log\n";
    unsigned failed=0;
    for (const auto& item:results) {
        failed+=!item.passed;
        csv << item.name << ',' << (item.passed?"PASS":"FAIL") << ','
            << item.code << ',' << item.log.generic_string() << '\n';
    }
    std::cout << "\nCases: " << results.size() << "  Passed: " << results.size()-failed
              << "  Failed: " << failed << '\n';
    std::cout << "Overall: " << (failed?"FAIL":"PASS") << '\n';
    std::cout << "Detailed logs: results/logs\n";
    return failed?1:0;
}
} // namespace suite

#define NOC_MANIFEST 0
#include <map>
// One setup, collection loop and checker for all routing/traffic combinations.
namespace traffic {
using namespace sc_core;
using namespace noc;
struct Config {
    RoutingMode mode = RoutingMode::XY;
    TrafficPattern pattern = TrafficPattern::UNIFORM_RANDOM;
    double probability = 0.10;
    unsigned seed = 101, hotspot = 4, cycles = 500, length = 4;
    bool buffered_legacy = false;
};
Config parse(int argc, char** argv) {
    if (argc < 5 || argc > 7)
        throw std::invalid_argument("Arguments: xy|west_first uniform|hotspot|transpose probability seed [hotspot] [cycles]");
    Config cfg;
    std::string mode=argv[1], pattern=argv[2];
    if (mode=="xy") cfg.mode=RoutingMode::XY;
    else if (mode=="west_first") cfg.mode=RoutingMode::WEST_FIRST;
    else throw std::invalid_argument("Unknown routing mode");
    if (pattern=="uniform") cfg.pattern=TrafficPattern::UNIFORM_RANDOM;
    else if (pattern=="hotspot") cfg.pattern=TrafficPattern::HOTSPOT;
    else if (pattern=="transpose") cfg.pattern=TrafficPattern::TRANSPOSE;
    else throw std::invalid_argument("Unknown traffic pattern");
    auto number=[](const char* value) {
        const std::string text=value;
        if (text.empty() || text.find_first_not_of("0123456789")!=std::string::npos)
            throw std::invalid_argument("Expected unsigned integer");
        const auto parsed=std::stoull(text);
        if (parsed>std::numeric_limits<unsigned>::max()) throw std::invalid_argument("Integer out of range");
        return static_cast<unsigned>(parsed);
    };
    std::size_t used=0;
    cfg.probability=std::stod(argv[3],&used);
    if (used!=std::string(argv[3]).size() || !std::isfinite(cfg.probability) ||
        cfg.probability<=0 || cfg.probability>1) throw std::invalid_argument("Probability must be in (0,1]");
    cfg.seed=number(argv[4]);
    if (argc>5) cfg.hotspot=number(argv[5]);
    if (argc>6) cfg.cycles=number(argv[6]);
    if (cfg.hotspot>=9 || cfg.cycles==0 || cfg.cycles>10000)
        throw std::invalid_argument("Hotspot must be 0..8 and cycles 1..10000");
    return cfg;
}
int run_traffic_test(const Config& cfg) {
    unsigned passed=0, failed=0;
    auto check=[&](bool okay,const std::string& label) {
        ++(okay?passed:failed);
        std::cout << (okay?"[PASS] ":"[FAIL] ") << label << '\n';
    };
    const char* mode=cfg.mode==RoutingMode::XY?"XY":"WEST-FIRST";
    const char* pattern=cfg.pattern==TrafficPattern::UNIFORM_RANDOM?"Uniform Random":
                        cfg.pattern==TrafficPattern::HOTSPOT?"Hotspot":"Transpose";
    std::cout << "Routing: " << mode << "\nTraffic: " << pattern
              << "\nInjection probability: " << cfg.probability << "\nRandom seed: " << cfg.seed
              << "\nGeneration cycles: " << cfg.cycles << "\nPacket length: " << cfg.length << '\n';
#if NOC_MANIFEST
    const auto manifest=build_traffic_manifest(cfg.pattern,cfg.probability,cfg.seed,cfg.hotspot,cfg.length,cfg.cycles);
    if (manifest.packets.size()>65536) throw std::runtime_error("Manifest exceeds unique 16-bit packet IDs");
    check(write_traffic_manifest_csv(manifest,"traffic_manifest.csv"),"Traffic manifest CSV written");
    std::cout << "Manifest packets: " << manifest.packets.size()
              << "\nManifest flits: " << manifest.total_flits
              << "\nManifest replay cycles: " << manifest.replay_cycles
              << "\nManifest FNV-1a hash: 0x" << std::hex << manifest.hash << std::dec << '\n';
    unsigned local_packets=0, total_hops=0;
    for (const auto& packet:manifest.packets) {
        local_packets+=packet.source==packet.destination;
        total_hops+=std::abs(int(packet.source%3)-int(packet.destination%3))+
                    std::abs(int(packet.source/3)-int(packet.destination/3));
    }
    std::cout << "Manifest local packets: " << local_packets << "\nMean minimal hops: "
              << (manifest.packets.empty()?0.0:double(total_hops)/manifest.packets.size()) << '\n';
#endif
    sc_clock clk("clk",10,SC_NS);
    sc_signal<bool> reset("reset");
    SystemCNoCTraffic system("system",cfg.pattern,cfg.probability,cfg.seed,cfg.hotspot,cfg.mode);
#if NOC_MANIFEST
    system.load_manifest(manifest);
#endif
    system.clk(clk); system.reset(reset);
    system.set_packet_length_range(cfg.length,cfg.length);
    sc_vector<sc_fifo<Flit>> received("receive_channels");
    received.init(9,[](const char* name,std::size_t) { return new sc_fifo<Flit>(name,256); });
    for (unsigned pe=0;pe<9;++pe) system.received_out[pe](received[pe]);
    PacketScoreboard scoreboard;
#if NOC_MANIFEST
    for (const auto& packet:manifest.packets)
        scoreboard.expect_packet(packet.packet_id,packet.source,packet.destination,packet.length);
#endif
    std::uint64_t collected=0, accepted=0;
    std::array<std::uint64_t,9> collected_by_pe{};
    bool payload_ok=true, order_ok=true;
    std::map<unsigned,unsigned> next_sequence;
    auto consume=[&]() {
        for (unsigned pe=0;pe<9;++pe) {
            Flit flit{};
            while (received[pe].nb_read(flit)) {
                ++collected; ++collected_by_pe[pe];
                accepted+=scoreboard.observe(pe,flit);
                // Check data and order independently of the unchanged scoreboard.
                payload_ok = payload_ok && get_payload(flit)==((get_packet_id(flit)<<8)|get_sequence(flit));
                order_ok = order_ok && get_sequence(flit)==next_sequence[get_packet_id(flit)]++;
            }
        }
    };
    auto sum_tx=[&]() { std::uint64_t n=0; for(unsigned pe=0;pe<9;++pe) n+=system.get_pe_transmitted_flits(pe); return n; };
    auto sum_rx=[&]() { std::uint64_t n=0; for(unsigned pe=0;pe<9;++pe) n+=system.get_pe_received_flits(pe); return n; };
    auto drained=[&]() {
        return system.get_generated_packets()==system.get_completed_injection_packets() &&
               system.get_generated_flits()==sum_tx() && sum_tx()==sum_rx() && sum_rx()==collected;
    };
    reset.write(true); sc_start(20,SC_NS);
    reset.write(false); sc_start(10,SC_NS);
    const auto generated_before=system.get_generated_packets();
    if (cfg.buffered_legacy) sc_start(static_cast<double>(cfg.cycles)*10,SC_NS);
    else for(unsigned cycle=0;cycle<cfg.cycles;++cycle) { sc_start(10,SC_NS); consume(); }
    const auto generated_at_cutoff=system.get_generated_packets();
#if !NOC_MANIFEST
    system.set_injection_probability(0.0);
#endif
    unsigned drain_cycles=0;
    bool completed=false;
    if (cfg.buffered_legacy) {
        sc_start(2000,SC_NS); consume(); drain_cycles=200; completed=drained();
    } else {
        const unsigned timeout=cfg.cycles==500?10000:100000;
        for (;drain_cycles<timeout;++drain_cycles) {
            sc_start(10,SC_NS); consume();
            if (drained()) { completed=true; ++drain_cycles; break; }
        }
    }
    consume();
    const auto packets=system.get_generated_packets(), flits=system.get_generated_flits();
    std::cout << "Generated packets: " << packets << "\nCompleted injection packets: "
              << system.get_completed_injection_packets() << "\nGenerated flits: " << flits
              << "\nPE transmitted flits: " << sum_tx() << "\nPE received flits: " << sum_rx()
              << "\nCollected flits: " << collected << "\nDrain cycles: " << drain_cycles << '\n';
#if NOC_MANIFEST
    std::cout << "Manifest scheduled flits: " << system.get_manifest_scheduled_flits()
              << "\nManifest FIFO-forward backpressure events: " << system.get_manifest_forward_backpressure() << '\n';
    check(system.get_manifest_scheduled_flits()==manifest.total_flits,"All manifest events scheduled");
    check(flits==manifest.total_flits,"Replayed flits match manifest");
    check(packets==manifest.packets.size(),"Packet count matches independent manifest");
#else
    check(packets>generated_before,"Traffic generator produced packets");
#endif
    check(generated_at_cutoff<=packets,"Generator cutoff counters consistent");
    check(completed,"Network drained before timeout");
    check(packets==system.get_completed_injection_packets(),"All packets completely injected");
    check(flits==sum_tx() && sum_tx()==sum_rx() && sum_rx()==collected,"All flit counts conserved");
    const auto report=scoreboard.finalize(packets,cfg.length);
    std::cout << "Unique received packets: " << report.unique_packets << "\nComplete packets: " << report.complete_packets
              << "\nIncomplete packets: " << report.incomplete_packets << "\nMissing packets: " << report.missing_packets
              << "\nReceived flits: " << report.received_flits << "\nDuplicate flits: " << report.duplicate_flits
              << "\nInvalid flits: " << report.invalid_flits << "\nWrong-destination flits: " << report.wrong_destination_flits
              << "\nMetadata errors: " << report.metadata_errors << "\nPacket-format errors: " << report.packet_format_errors << '\n';
    check(accepted==collected && report.received_flits==collected,"All collected flits accepted and counted");
    check(payload_ok && order_ok,"Traffic payload and per-packet arrival order preserved");
    check(report.unique_packets==packets && report.complete_packets==packets,"Every generated packet complete");
    check(report.passed,"Packet scoreboard reports PASS");
#if NOC_MANIFEST
    check(report.manifest_errors==0,"Received packet metadata matches manifest");
#endif
    if (cfg.pattern==TrafficPattern::HOTSPOT) {
        std::cout << "Flits received at R" << cfg.hotspot << ": " << collected_by_pe[cfg.hotspot] << '\n';
        check(collected_by_pe[cfg.hotspot]>0 && collected_by_pe[cfg.hotspot]==collected,"All hotspot traffic delivered to configured PE");
    }
    std::uint64_t heads=0,equivalent=0,alternatives=0,overrides=0,contention=0,traces=0;
    std::array<std::uint64_t,5> outputs{};
    for (unsigned pe=0;pe<9;++pe) {
        check(system.get_pe_protocol_errors(pe)==0,"PE protocol errors zero");
        check(system.get_router_protocol_errors(pe)==0,"Router protocol errors zero");
        const auto& stats=system.get_router_routing_statistics(pe);
        const auto& trace=system.get_router_routing_trace(pe);
        heads+=stats.successful_head_decisions; equivalent+=stats.xy_equivalent_decisions;
        alternatives+=stats.adaptive_alternative_decisions; overrides+=stats.credit_override_decisions;
        contention+=stats.contention_events; traces+=trace.size();
        for(unsigned p=0;p<5;++p) outputs[p]+=stats.output_selections[p];
    }
    std::cout << "Successful HEAD decisions: " << heads << "\nTrace entries: " << traces
              << "\nXY-equivalent decisions: " << equivalent << "\nAdaptive alternative decisions: " << alternatives
              << "\nCredit-override decisions: " << overrides << "\nContention events: " << contention << '\n';
    for(unsigned p=0;p<5;++p) std::cout << port_to_string(static_cast<Port>(p)) << " selections: " << outputs[p] << '\n';
    check(heads>0 && heads==traces,"One trace entry per committed HEAD decision");
    check(equivalent+alternatives==heads && overrides<=heads,"Routing classifications account for HEAD transfers");
    if (cfg.mode==RoutingMode::XY) check(alternatives==0,"XY makes no adaptive alternative decisions");
    const auto latency=system.get_packet_latency_report(10.0);
    const auto& records=system.get_packet_latency_records();
    std::vector<double> values;
    for(const auto& record:records) values.push_back(record.latency.to_seconds()*1e8);
    std::sort(values.begin(),values.end());
    const double mean=values.empty()?0:std::accumulate(values.begin(),values.end(),0.0)/values.size();
    auto percentile=[&](double p) { return values.empty()?0:values[std::max<std::size_t>(1,std::size_t(std::ceil(p*values.size())))-1]; };
    const double median=values.empty()?0:values.size()%2?values[values.size()/2]:(values[values.size()/2-1]+values[values.size()/2])/2;
    double variance=0; for(double value:values) variance+=(value-mean)*(value-mean);
    const double sd=values.empty()?0:std::sqrt(variance/values.size());
    check(records.size()==packets && latency.completed_samples==packets,"One latency sample per packet");
    check(latency.passed && !latency.pending_packets && !latency.unmatched_tail_events && !latency.duplicate_head_events,"Latency instrumentation has no unmatched or pending events");
    check(std::abs(mean-latency.average_cycles)<1e-6 && std::abs(median-latency.median_cycles)<1e-6 &&
          std::abs(percentile(.95)-latency.p95_cycles)<1e-6 && std::abs(percentile(.99)-latency.p99_cycles)<1e-6 &&
          std::abs(sd-latency.standard_deviation_cycles)<1e-6,"Latency statistics match independently recomputed samples");
    check(!values.empty() && latency.minimum_cycles>0 && percentile(.95)>=median && percentile(.99)>=percentile(.95) &&
          percentile(.99)<=latency.maximum_cycles,"Latency statistics positive and ordered");
    std::cout << "Average latency: " << latency.average_cycles << " cycles\nMinimum latency: " << latency.minimum_cycles
              << " cycles\nMaximum latency: " << latency.maximum_cycles << " cycles\nMedian latency (P50): " << latency.median_cycles
              << " cycles\n95th percentile latency (P95): " << latency.p95_cycles << " cycles\n99th percentile latency (P99): "
              << latency.p99_cycles << " cycles\nStandard deviation: " << latency.standard_deviation_cycles
              << " cycles\nAverage latency: " << latency.average_ns << " ns\n";
    std::cout << "Total Passed: " << passed << "\nTotal Failed: " << failed << '\n'
              << mode << ' ' << pattern << " TEST: " << (failed?"FAIL":"PASS") << '\n';
    return failed?1:0;
}
int entry(int argc,char** argv) { return run_traffic_test(parse(argc,argv)); }
} // namespace traffic

// Original test source: src/arbiter_test.cpp
namespace case_arbiter_test {

using namespace noc;

int passed = 0;
int failed = 0;

void expect(bool condition, const std::string& test_name) {

    if (condition) {
        std::cout << "[PASS] " << test_name << '\n';
        passed++;
    }
    else {
        std::cout << "[FAIL] " << test_name << '\n';
        failed++;
    }
}

int entry() {

    std::cout << "\n====================================\n";
    std::cout << "  ROUND-ROBIN ARBITER TESTS\n";
    std::cout << "====================================\n\n";

    RoundRobinArbiter arbiter;

    // GROUP 1: INITIAL STATE AND RESET

    expect(
        arbiter.get_priority_pointer() == 0,
        "Initial priority is input 0");

    RoundRobinArbiter::RequestVector requests{};

    RoundRobinArbiter::Grant grant = arbiter.select(requests);

    expect(
        !grant.valid,
        "No grant when there are no requests");

    expect(
        arbiter.get_priority_pointer() == 0,
        "Priority unchanged when no request exists");

    // GROUP 2: SINGLE REQUEST

    requests = {false, false, true, false, false};

    grant = arbiter.select(requests);

    expect(
        grant.valid && grant.input_index == 2,
        "Single request from input 2 is granted");

    expect(
        arbiter.get_priority_pointer() == 0,
        "Selection alone does not advance priority");

    expect(
        arbiter.commit(grant.input_index),
        "Successful grant can be committed");

    expect(
        arbiter.get_priority_pointer() == 3,
        "Priority advances to input 3 after input 2 wins");

    // GROUP 3: ROUND-ROBIN PRIORITY

    arbiter.reset();

    requests = {true, false, true, false, true};

    grant = arbiter.select(requests);

    expect(
        grant.valid && grant.input_index == 0,
        "Input 0 wins when initial priority is 0");

    arbiter.commit(grant.input_index);

    grant = arbiter.select(requests);

    expect(
        grant.valid && grant.input_index == 2,
        "Input 2 wins after input 0");

    arbiter.commit(grant.input_index);

    grant = arbiter.select(requests);

    expect(
        grant.valid && grant.input_index == 4,
        "Input 4 wins after input 2");

    arbiter.commit(grant.input_index);

    grant = arbiter.select(requests);

    expect(
        grant.valid && grant.input_index == 0,
        "Priority wraps around to input 0");

    // GROUP 4: PRIORITY POINTER STABILITY

    arbiter.reset();

    requests = {false, true, false, true, false};

    grant = arbiter.select(requests);

    expect(
        grant.valid && grant.input_index == 1,
        "Input 1 selected");

    expect(
        arbiter.get_priority_pointer() == 0,
        "Pointer unchanged before transfer");

    // Simulate downstream not accepting the transfer:
    // Do not call commit().
    expect(
        arbiter.get_priority_pointer() == 0,
        "Pointer remains unchanged after unsuccessful transfer");

    grant = arbiter.select(requests);

    expect(
        grant.valid && grant.input_index == 1,
        "Same input retains priority when transfer fails");

    // GROUP 5: WRAPAROUND

    arbiter.reset();

    requests = {true, true, true, true, true};

    // Perform four successful transfers.
    // Priority advances from 0 to 4.
    for (std::size_t expected = 0; expected < 4; expected++) {

        grant = arbiter.select(requests);

        expect(
            grant.valid && grant.input_index == expected,
            "Round-robin grant follows expected input order");

        arbiter.commit(grant.input_index);
    }

    // Only inputs 0 and 4 are now requesting.
    requests = {true, false, false, false, true};

    grant = arbiter.select(requests);

    expect(
        grant.valid && grant.input_index == 4,
        "Input 4 selected before wraparound");

    arbiter.commit(grant.input_index);

    grant = arbiter.select(requests);

    expect(
        grant.valid && grant.input_index == 0,
        "Input 0 selected after wraparound");

    // GROUP 6: INVALID GRANT

    arbiter.reset();

    expect(
        !arbiter.commit(5),
        "Out-of-range grant rejected");

    expect(
        arbiter.get_priority_pointer() == 0,
        "Invalid grant does not change priority");

    // GROUP 7: INDEPENDENT ARBITERS

    RoundRobinArbiter arbiter_a;
    RoundRobinArbiter arbiter_b;

    RoundRobinArbiter::RequestVector independent_requests{
        true, false, true, false, false
    };

    grant = arbiter_a.select(independent_requests);

    arbiter_a.commit(grant.input_index);

    expect(
        arbiter_a.get_priority_pointer() == 1,
        "Arbiter A priority advances");

    expect(
        arbiter_b.get_priority_pointer() == 0,
        "Arbiter B priority remains independent");

    // TEST SUMMARY

    std::cout << "\n====================================\n";
    std::cout << "          TEST SUMMARY\n";
    std::cout << "====================================\n";

    std::cout << "Passed : " << passed << '\n';
    std::cout << "Failed : " << failed << '\n';
    std::cout << "Total  : " << passed + failed << '\n';

    if (failed == 0) {
        std::cout << "\nALL ARBITER TESTS PASSED!\n";
    }
    else {
        std::cout << "\nSOME ARBITER TESTS FAILED!\n";
    }

    return (failed == 0) ? 0 : 1;
}

} // namespace case_arbiter_test

// Original test source: src/credit_cycle_test.cpp
namespace case_credit_cycle_test {

using namespace noc;

int passed = 0;
int failed = 0;

void check(bool condition, const std::string& name)
{
    if (condition) {
        ++passed;
        std::cout << "[PASS] " << name << '\n';
    } else {
        ++failed;
        std::cout << "[FAIL] " << name << '\n';
    }
}

int entry()
{
    std::cout << "\n====================================\n";
    std::cout << "  ATOMIC CREDIT CYCLE TESTS\n";
    std::cout << "====================================\n\n";

    CreditManager credits(4);

    // TEST 1: INITIAL STATE

    check(
        credits.get_available_credits() == 4,
        "Initial available credits are four"
    );

    check(
        credits.invariant_valid(),
        "Initial credit invariant holds"
    );

    // TEST 2: CREATE A STATE WITH ALL FOUR RESOURCES
    //
    // Required state:
    // C = 1, O = 1, F = 1, R = 1
    // C + O + F + R = 4

    CreditManager::CycleEvents events{};

    // Send three flits.
    for (int i = 0; i < 3; ++i) {
        events = {};
        events.send = true;

        const auto result = credits.cycle(events);

        check(
            result.send_accepted,
            "Setup transmission accepted"
        );
    }

    // Arrive two flits.
    for (int i = 0; i < 2; ++i) {
        events = {};
        events.arrive = true;

        const auto result = credits.cycle(events);

        check(
            result.arrive_accepted,
            "Setup flit arrival accepted"
        );
    }

    // Dequeue one flit.
    events = {};
    events.dequeue = true;

    const auto dequeue_result = credits.cycle(events);

    check(
        dequeue_result.dequeue_accepted,
        "Setup downstream dequeue accepted"
    );

    const auto before = credits.get_state();

    check(
        before.available_credits == 1 &&
        before.fifo_occupancy == 1 &&
        before.forward_pending == 1 &&
        before.return_pending == 1,
        "All four credit resources are available"
    );

    check(
        credits.invariant_valid(),
        "Invariant holds before simultaneous events"
    );

    // TEST 3: ALL FOUR EVENTS ON THE SAME EDGE

    events = {};
    events.send = true;
    events.arrive = true;
    events.dequeue = true;
    events.return_credit = true;

    const auto simultaneous_result =
        credits.cycle(events);

    check(
        simultaneous_result.send_accepted,
        "Simultaneous send accepted"
    );

    check(
        simultaneous_result.arrive_accepted,
        "Simultaneous arrival accepted"
    );

    check(
        simultaneous_result.dequeue_accepted,
        "Simultaneous dequeue accepted"
    );

    check(
        simultaneous_result.return_accepted,
        "Simultaneous credit return accepted"
    );

    const auto after = credits.get_state();

    check(
        after.available_credits == before.available_credits,
        "Available credits remain unchanged"
    );

    check(
        after.fifo_occupancy == before.fifo_occupancy,
        "FIFO occupancy remains unchanged"
    );

    check(
        after.forward_pending == before.forward_pending,
        "Forward pipeline occupancy remains unchanged"
    );

    check(
        after.return_pending == before.return_pending,
        "Return pipeline occupancy remains unchanged"
    );

    check(
        credits.invariant_valid(),
        "Invariant holds after simultaneous events"
    );

    // TEST 4: EVENTS REJECTED WITHOUT RESOURCES

    credits.reset();

    events = {};
    events.arrive = true;
    events.dequeue = true;
    events.return_credit = true;

    const auto rejected_result = credits.cycle(events);

    check(
        !rejected_result.arrive_accepted,
        "Arrival rejected without pending flit"
    );

    check(
        !rejected_result.dequeue_accepted,
        "Dequeue rejected when FIFO is empty"
    );

    check(
        !rejected_result.return_accepted,
        "Credit return rejected without pending credit"
    );

    check(
        credits.invariant_valid(),
        "Invariant holds after rejected events"
    );

    // SUMMARY

    std::cout << "\n====================================\n";
    std::cout << "          TEST SUMMARY\n";
    std::cout << "====================================\n";

    std::cout << "Passed : " << passed << '\n';
    std::cout << "Failed : " << failed << '\n';
    std::cout << "Total  : " << passed + failed << '\n';

    if (failed == 0) {
        std::cout << "\nALL ATOMIC CREDIT TESTS PASSED!\n";
    }

    return failed == 0 ? 0 : 1;
}

} // namespace case_credit_cycle_test

// Original test source: src/credit_test.cpp
namespace case_credit_test {

using namespace noc;

int passed = 0;
int failed = 0;

void expect(bool condition, const std::string& test_name) {

    if (condition) {
        std::cout << "[PASS] " << test_name << '\n';
        passed++;
    }
    else {
        std::cout << "[FAIL] " << test_name << '\n';
        failed++;
    }
}

int entry() {

    std::cout << "\n====================================\n";
    std::cout << "  CREDIT-BASED FLOW CONTROL TESTS\n";
    std::cout << "====================================\n\n";

    CreditManager credits;

    // GROUP 1: INITIAL STATE

    expect(
        credits.get_depth() == 4,
        "Default FIFO depth is 4");

    expect(
        credits.get_available_credits() == 4,
        "Initial available credits equal 4");

    expect(
        credits.get_fifo_occupancy() == 0,
        "Initial FIFO occupancy is 0");

    expect(
        credits.get_pending_total() == 0,
        "Initial pending pipeline count is 0");

    expect(
        credits.can_send(),
        "Transmission allowed initially");

    expect(
        !credits.can_arrive(),
        "Arrival unavailable without pending flit");

    expect(
        !credits.can_dequeue(),
        "Dequeue unavailable when FIFO is empty");

    expect(
        !credits.can_return_credit(),
        "Credit return unavailable initially");

    expect(
        credits.invariant_valid(),
        "Initial credit invariant holds");

    // GROUP 2: SEND FLITS

    expect(
        credits.send_flit(),
        "First flit successfully transmitted");

    expect(
        credits.get_available_credits() == 3 &&
        credits.get_forward_pending() == 1,
        "First transmission consumes one credit");

    expect(
        credits.send_flit(),
        "Second flit successfully transmitted");

    expect(
        credits.send_flit(),
        "Third flit successfully transmitted");

    expect(
        credits.send_flit(),
        "Fourth flit successfully transmitted");

    expect(
        credits.get_available_credits() == 0 &&
        credits.get_forward_pending() == 4,
        "All four credits consumed");

    expect(
        !credits.can_send(),
        "Transmission blocked when credits are exhausted");

    expect(
        !credits.send_flit(),
        "Fifth transmission rejected");

    expect(
        credits.invariant_valid(),
        "Invariant holds after credit exhaustion");

    // GROUP 3: FLITS ARRIVE DOWNSTREAM

    expect(
        credits.arrive_flit(),
        "First flit arrives downstream");

    expect(
        credits.get_forward_pending() == 3 &&
        credits.get_fifo_occupancy() == 1,
        "First flit moves into downstream FIFO");

    expect(
        credits.arrive_flit(),
        "Second flit arrives downstream");

    expect(
        credits.arrive_flit(),
        "Third flit arrives downstream");

    expect(
        credits.arrive_flit(),
        "Fourth flit arrives downstream");

    expect(
        credits.get_fifo_occupancy() == 4,
        "Downstream FIFO reaches full capacity");

    expect(
        !credits.can_arrive(),
        "No pending flit remains to arrive");

    expect(
        !credits.can_dequeue() == false,
        "Dequeue allowed when FIFO is full");

    expect(
        credits.invariant_valid(),
        "Invariant holds with full FIFO");

    // GROUP 4: DOWNSTREAM DEQUEUE

    expect(
        credits.dequeue_flit(),
        "First downstream dequeue succeeds");

    expect(
        credits.get_fifo_occupancy() == 3 &&
        credits.get_return_pending() == 1,
        "Freed slot enters return pipeline");

    expect(
        credits.get_available_credits() == 0,
        "Credit not restored before return arrives");

    expect(
        credits.dequeue_flit(),
        "Second downstream dequeue succeeds");

    expect(
        credits.dequeue_flit(),
        "Third downstream dequeue succeeds");

    expect(
        credits.dequeue_flit(),
        "Fourth downstream dequeue succeeds");

    expect(
        credits.get_fifo_occupancy() == 0 &&
        credits.get_return_pending() == 4,
        "All four slots enter return pipeline");

    expect(
        !credits.can_dequeue(),
        "Dequeue blocked when FIFO is empty");

    expect(
        !credits.dequeue_flit(),
        "Extra dequeue rejected");

    expect(
        credits.invariant_valid(),
        "Invariant holds with all credits pending return");

    // GROUP 5: CREDIT RETURN

    expect(
        credits.return_credit(),
        "First credit successfully returned");

    expect(
        credits.get_available_credits() == 1 &&
        credits.get_return_pending() == 3,
        "First returned credit restores availability");

    expect(
        credits.send_flit(),
        "New transmission allowed after credit return");

    expect(
        credits.get_available_credits() == 0,
        "New transmission consumes returned credit");

    expect(
        credits.get_forward_pending() == 1,
        "New flit enters forward pipeline");

    expect(
        credits.invariant_valid(),
        "Invariant holds after return and retransmission");

    // GROUP 6: PIPELINE COMPLETION

    expect(
        credits.return_credit(),
        "Second credit returned");

    expect(
        credits.return_credit(),
        "Third credit returned");

    expect(
        credits.return_credit(),
        "Fourth credit returned");

    expect(
        credits.get_available_credits() == 3,
        "Three credits available after returns");

    expect(
        credits.arrive_flit(),
        "Newly transmitted flit arrives downstream");

    expect(
        credits.get_fifo_occupancy() == 1,
        "New flit occupies downstream FIFO");

    expect(
        credits.invariant_valid(),
        "Invariant holds after pipeline completion");

    // GROUP 7: CUSTOM FIFO DEPTH

    CreditManager custom_credits(2);

    expect(
        custom_credits.get_depth() == 2 &&
        custom_credits.get_available_credits() == 2,
        "Custom FIFO depth initializes correctly");

    expect(
        custom_credits.send_flit() &&
        custom_credits.send_flit(),
        "Custom depth allows two transmissions");

    expect(
        !custom_credits.send_flit(),
        "Custom depth prevents third transmission");

    expect(
        custom_credits.invariant_valid(),
        "Custom depth invariant holds");

    // GROUP 8: RESET

    credits.reset();

    expect(
        credits.get_available_credits() == 4,
        "Reset restores four credits");

    expect(
        credits.get_fifo_occupancy() == 0,
        "Reset clears FIFO occupancy");

    expect(
        credits.get_forward_pending() == 0 &&
        credits.get_return_pending() == 0,
        "Reset clears both pipeline counts");

    expect(
        credits.invariant_valid(),
        "Invariant holds after reset");

    // GROUP 9: INVALID CONSTRUCTION

    bool exception_caught = false;

    try {
        CreditManager invalid_credits(0);
    }
    catch (const std::invalid_argument&) {
        exception_caught = true;
    }

    expect(
        exception_caught,
        "Zero FIFO depth rejected");

    // TEST SUMMARY

    std::cout << "\n====================================\n";
    std::cout << "          TEST SUMMARY\n";
    std::cout << "====================================\n";

    std::cout << "Passed : " << passed << '\n';
    std::cout << "Failed : " << failed << '\n';
    std::cout << "Total  : " << passed + failed << '\n';

    if (failed == 0) {
        std::cout << "\nALL CREDIT TESTS PASSED!\n";
    }
    else {
        std::cout << "\nSOME CREDIT TESTS FAILED!\n";
    }

    return (failed == 0) ? 0 : 1;
}

} // namespace case_credit_test

// Original test source: src/crossbar_test.cpp
namespace case_crossbar_test {

using namespace noc;

int passed = 0;
int failed = 0;

void expect(bool condition, const std::string& test_name) {

    if (condition) {
        std::cout << "[PASS] " << test_name << '\n';
        passed++;
    }
    else {
        std::cout << "[FAIL] " << test_name << '\n';
        failed++;
    }
}

// Create a test flit with a unique value.
Flit make_test_flit(uint64_t value) {

    Flit flit{};

    flit.lower = value;
    flit.upper = 0;

    return flit;
}

bool same_flit(const Flit& a, const Flit& b) {

    return a.lower == b.lower &&
           a.upper == b.upper;
}

int entry() {

    std::cout << "\n====================================\n";
    std::cout << "       5x5 CROSSBAR TESTS\n";
    std::cout << "====================================\n\n";

    Crossbar crossbar;

    // GROUP 1: INITIAL STATE

    expect(
        crossbar.get_connection_count() == 0,
        "No connections initially");

    expect(
        !crossbar.is_input_connected(0),
        "LOCAL input initially disconnected");

    expect(
        !crossbar.is_output_used(2),
        "EAST output initially unused");

    expect(
        crossbar.get_connected_output(0) == -1,
        "Unconnected input returns -1");

    // GROUP 2: SINGLE CONNECTION

    expect(
        crossbar.connect(0, 2),
        "LOCAL input connects to EAST output");

    expect(
        crossbar.is_input_connected(0),
        "LOCAL input connection detected");

    expect(
        crossbar.is_output_used(2),
        "EAST output marked as used");

    expect(
        crossbar.get_connected_output(0) == 2,
        "Connected output correctly identified");

    expect(
        crossbar.get_connection_count() == 1,
        "Connection count equals one");

    // GROUP 3: INPUT CONFLICT

    expect(
        !crossbar.connect(0, 3),
        "Already connected input cannot connect again");

    expect(
        crossbar.get_connection_count() == 1,
        "Connection count unchanged after input conflict");

    // GROUP 4: OUTPUT CONFLICT

    expect(
        !crossbar.connect(1, 2),
        "Two inputs cannot use the same output");

    expect(
        crossbar.get_connected_output(0) == 2,
        "Original connection remains unchanged");

    expect(
        !crossbar.is_input_connected(1),
        "Conflicting input remains disconnected");

    // GROUP 5: MULTIPLE SIMULTANEOUS CONNECTIONS

    crossbar.reset();

    expect(
        crossbar.connect(0, 2),
        "LOCAL to EAST connection established");

    expect(
        crossbar.connect(1, 3),
        "NORTH to SOUTH connection established");

    expect(
        crossbar.connect(4, 0),
        "WEST to LOCAL connection established");

    expect(
        crossbar.get_connection_count() == 3,
        "Three independent connections established");

    // GROUP 6: FLIT TRANSFER

    Crossbar::FlitArray inputs{};
    Crossbar::FlitArray outputs{};

    inputs[0] = make_test_flit(100);
    inputs[1] = make_test_flit(200);
    inputs[4] = make_test_flit(500);

    Crossbar::TransferResult result =
        crossbar.transfer(inputs, outputs);

    expect(
        result.transfer_count == 3,
        "Three simultaneous transfers completed");

    expect(
        result.transferred[0] &&
        result.transferred[1] &&
        result.transferred[4],
        "Correct input transfer flags set");

    expect(
        !result.transferred[2] &&
        !result.transferred[3],
        "Unconnected inputs do not transfer");

    expect(
        same_flit(outputs[2], inputs[0]),
        "LOCAL input flit delivered to EAST output");

    expect(
        same_flit(outputs[3], inputs[1]),
        "NORTH input flit delivered to SOUTH output");

    expect(
        same_flit(outputs[0], inputs[4]),
        "WEST input flit delivered to LOCAL output");

    // GROUP 7: DISCONNECT

    expect(
        crossbar.disconnect(0),
        "LOCAL input connection removed");

    expect(
        !crossbar.is_input_connected(0),
        "LOCAL input now disconnected");

    expect(
        !crossbar.is_output_used(2),
        "EAST output becomes available");

    expect(
        crossbar.get_connection_count() == 2,
        "Connection count decreases after disconnect");

    expect(
        crossbar.connect(2, 2),
        "Released EAST output can be reused");

    // GROUP 8: INVALID PORTS

    expect(
        !crossbar.connect(5, 0),
        "Invalid input index rejected");

    expect(
        !crossbar.connect(0, 5),
        "Invalid output index rejected");

    expect(
        !crossbar.is_input_connected(5),
        "Invalid input connection query handled");

    expect(
        !crossbar.is_output_used(5),
        "Invalid output query handled");

    expect(
        crossbar.get_connected_output(5) == -1,
        "Invalid input output lookup returns -1");

    expect(
        !crossbar.disconnect(5),
        "Invalid disconnect request rejected");

    // GROUP 9: RESET

    crossbar.reset();

    expect(
        crossbar.get_connection_count() == 0,
        "Reset clears all connections");

    bool all_inputs_free = true;
    bool all_outputs_free = true;

    for (std::size_t i = 0; i < CROSSBAR_PORTS; i++) {

        if (crossbar.is_input_connected(i)) {
            all_inputs_free = false;
        }

        if (crossbar.is_output_used(i)) {
            all_outputs_free = false;
        }
    }

    expect(
        all_inputs_free,
        "All inputs disconnected after reset");

    expect(
        all_outputs_free,
        "All outputs available after reset");

    // TEST SUMMARY

    std::cout << "\n====================================\n";
    std::cout << "          TEST SUMMARY\n";
    std::cout << "====================================\n";

    std::cout << "Passed : " << passed << '\n';
    std::cout << "Failed : " << failed << '\n';
    std::cout << "Total  : " << passed + failed << '\n';

    if (failed == 0) {
        std::cout << "\nALL CROSSBAR TESTS PASSED!\n";
    }
    else {
        std::cout << "\nSOME CROSSBAR TESTS FAILED!\n";
    }

    return (failed == 0) ? 0 : 1;
}

} // namespace case_crossbar_test

// Original test source: src/deterministic_routing_demo.cpp
namespace case_deterministic_routing_demo {

namespace {

const char* port_name(noc::Port p)
{
    switch (p) {
        case noc::Port::LOCAL: return "LOCAL";
        case noc::Port::NORTH: return "NORTH";
        case noc::Port::EAST: return "EAST";
        case noc::Port::SOUTH: return "SOUTH";
        case noc::Port::WEST: return "WEST";
        default: return "UNKNOWN";
    }
}

int neighbor_for(int router, noc::Port p)
{
    return noc::get_neighbor(router, p);
}

noc::Port opposite_port(noc::Port p)
{
    switch (p) {
        case noc::Port::NORTH: return noc::Port::SOUTH;
        case noc::Port::SOUTH: return noc::Port::NORTH;
        case noc::Port::EAST: return noc::Port::WEST;
        case noc::Port::WEST: return noc::Port::EAST;
        default: return noc::Port::LOCAL;
    }
}

std::string candidate_list(const std::array<bool, 5>& candidates)
{
    std::string result;

    for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (!candidates[i]) {
            continue;
        }

        if (!result.empty()) {
            result += ",";
        }

        result += port_name(static_cast<noc::Port>(i));
    }

    return result.empty() ? "NONE" : result;
}

std::string credit_list(const std::array<std::size_t, 5>& credits)
{
    std::string result;

    for (std::size_t i = 0; i < credits.size(); ++i) {
        if (i != 0) {
            result += " ";
        }

        result += port_name(static_cast<noc::Port>(i));
        result += "=" + std::to_string(credits[i]);
    }

    return result;
}

// ROUTER-LEVEL WEST-FIRST CONGESTION FALLBACK TEST

bool run_west_first_congestion_test()
{
    constexpr int SOURCE = 6;
    constexpr int BACKGROUND_DESTINATION = 8;
    constexpr int TARGET_DESTINATION = 4;

    constexpr unsigned BACKGROUND_PACKET_ID = 0x100;
    constexpr unsigned TARGET_PACKET_ID = 0x42;
    constexpr unsigned PACKET_FLITS = 4;

    std::cout
        << "\n============================================================\n"
        << "TEST 1: WEST-FIRST ROUTER-LEVEL CONGESTION FALLBACK\n"
        << "============================================================\n";

    // This is an independent, router-level West-First experiment.
    // It runs in WEST_FIRST mode regardless of the end-to-end mode
    // selected on the command line. No SystemC PE queue is involved.

    noc::RouterCore router(
        SOURCE,
        noc::RoutingMode::WEST_FIRST
    );

    bool background_ok = true;

    // STEP 1: Send one complete background packet EAST.

    std::cout
        << "\n[STEP 1] Generating EAST output congestion\n"
        << "Router       : R6\n"
        << "Destination  : R8\n"
        << "Packet ID    : " << BACKGROUND_PACKET_ID << "\n"
        << "Packet flits : " << PACKET_FLITS << "\n";

    for (unsigned seq = 0; seq < PACKET_FLITS; ++seq) {

        noc::FlitType type = noc::FlitType::BODY;

        if (seq == 0) {
            type = noc::FlitType::HEAD;
        }
        else if (seq == PACKET_FLITS - 1) {
            type = noc::FlitType::TAIL;
        }

        const noc::Flit background_flit =
            noc::make_flit(
                type,
                BACKGROUND_PACKET_ID,
                SOURCE,
                BACKGROUND_DESTINATION,
                static_cast<uint8_t>(seq),
                noc::QoS::NORMAL,
                0xB6000000u | seq
            );

        // Offer the flit to the LOCAL input.
        if (!router.offer_flit(
                noc::Port::LOCAL,
                background_flit)) {

            background_ok = false;
            break;
        }

        // First tick: accept the ingress flit.
        router.tick();

        // Second tick: route and transfer the flit.
        const auto result = router.tick();

        const bool transferred_east =
            result.output_valid[
                static_cast<std::size_t>(noc::Port::EAST)
            ];

        const bool transferred_south =
            result.output_valid[
                static_cast<std::size_t>(noc::Port::SOUTH)
            ];

        if (!transferred_east || transferred_south) {
            background_ok = false;
            break;
        }

        std::cout
            << "  Background flit " << seq
            << " transferred EAST: PASS\n";
    }

    const unsigned east_credits =
        static_cast<unsigned>(
            router.get_available_credits(noc::Port::EAST)
        );

    const unsigned south_credits =
        static_cast<unsigned>(
            router.get_available_credits(noc::Port::SOUTH)
        );

    const bool east_reservation_released =
        !router.is_output_reserved(noc::Port::EAST);

    std::cout
        << "\n[STEP 1 RESULT]\n"
        << "Background packet transfer : "
        << (background_ok ? "PASS" : "FAIL") << "\n"
        << "EAST available credits     : "
        << east_credits << "\n"
        << "SOUTH available credits    : "
        << south_credits << "\n"
        << "EAST reservation released  : "
        << (east_reservation_released ? "YES" : "NO") << "\n";

    // Four EAST credits must be consumed.
    // The packet reservation must also be released.

    const bool congestion_created =
        background_ok &&
        east_credits == 0 &&
        south_credits == noc::RouterCore::FIFO_DEPTH &&
        east_reservation_released;

    if (!congestion_created) {
        std::cout
            << "\n[FAIL] Could not establish the required "
            << "router-level congestion condition.\n";

        return false;
    }

    // STEP 2: Submit target HEAD while EAST has zero credits.

    std::cout
        << "\n[STEP 2] Injecting target HEAD\n"
        << "Source       : R6\n"
        << "Destination  : R4\n"
        << "Packet ID    : " << TARGET_PACKET_ID << "\n";

    const noc::Flit target_head =
        noc::make_flit(
            noc::FlitType::HEAD,
            TARGET_PACKET_ID,
            SOURCE,
            TARGET_DESTINATION,
            0,
            noc::QoS::NORMAL,
            0xA5000000u
        );

    const bool target_offered =
        router.offer_flit(
            noc::Port::LOCAL,
            target_head
        );

    if (!target_offered) {
        std::cout
            << "[FAIL] Target HEAD could not be offered.\n";

        return false;
    }

    // First tick: accept target HEAD into LOCAL input FIFO.
    router.tick();

    // Second tick: perform the routing decision.
    const auto target_result = router.tick();

    const bool selected_east =
        target_result.output_valid[
            static_cast<std::size_t>(noc::Port::EAST)
        ];

    const bool selected_south =
        target_result.output_valid[
            static_cast<std::size_t>(noc::Port::SOUTH)
        ];

    std::cout
        << "\n[STEP 2 RESULT]\n"
        << "EAST credits before decision  : "
        << east_credits << "\n"
        << "SOUTH credits before decision : "
        << south_credits << "\n"
        << "Selected EAST                 : "
        << (selected_east ? "YES" : "NO") << "\n"
        << "Selected SOUTH                : "
        << (selected_south ? "YES" : "NO") << "\n";

    // STEP 3: Verify the West-First congestion fallback.
    // XY is the minimal-path reference (EAST); West-First legally
    // permits SOUTH as an alternative for this source/destination.

    const auto west_first_route =
        noc::compute_route(
            SOURCE,
            TARGET_DESTINATION,
            noc::Port::LOCAL,
            noc::RoutingMode::WEST_FIRST
        );

    const auto xy_route =
        noc::compute_route(
            SOURCE,
            TARGET_DESTINATION,
            noc::Port::LOCAL,
            noc::RoutingMode::XY
        );

    const bool xy_prefers_east =
        xy_route.status == noc::RouteStatus::SUCCESS &&
        xy_route.contains(noc::Port::EAST);

    const bool west_first_allows_south =
        west_first_route.status == noc::RouteStatus::SUCCESS &&
        west_first_route.contains(noc::Port::SOUTH);

    const bool west_first_fallback_pass =
        target_offered &&
        congestion_created &&
        xy_prefers_east &&
        west_first_allows_south &&
        selected_south &&
        !selected_east;

    std::cout
        << "\n[WEST-FIRST CONGESTION FALLBACK VERIFICATION]\n"
        << "XY preferred candidate       : "
        << (xy_prefers_east ? "EAST" : "NOT EAST") << "\n"
        << "West-First SOUTH candidate   : "
        << (west_first_allows_south ? "LEGAL" : "NOT LEGAL") << "\n"
        << "Actual selected output       : "
        << (selected_south ? "SOUTH" :
            selected_east ? "EAST" : "NONE") << "\n"
        << "West-First fallback          : "
        << (west_first_fallback_pass ? "PASS" : "FAIL") << "\n";

    std::cout
        << "\nTEST 1: "
        << (west_first_fallback_pass ? "PASS" : "FAIL")
        << "\n";

    return west_first_fallback_pass;
}

// END-TO-END SYSTEMC PACKET TEST

bool run_end_to_end_test(
    const std::string& mode_arg,
    noc::RoutingMode mode,
    int source,
    int destination)
{
    constexpr unsigned PACKET_ID = 0x42;
    constexpr unsigned PACKET_FLITS = 4;
    constexpr double CLOCK_PERIOD_NS = 10.0;

    std::cout
        << "\n============================================================\n"
        << "TEST 2: END-TO-END SYSTEMC PACKET VERIFICATION\n"
        << "============================================================\n";

    sc_core::sc_clock clk(
        "clk",
        sc_core::sc_time(CLOCK_PERIOD_NS, sc_core::SC_NS)
    );

    sc_core::sc_signal<bool> reset("reset");

    SystemCNoC noc_system("noc_system", mode);

    noc_system.clk(clk);
    noc_system.reset(reset);

    sc_core::sc_vector<sc_core::sc_fifo<noc::Flit>>
        traffic_channels("traffic_channels");

    sc_core::sc_vector<sc_core::sc_fifo<noc::Flit>>
        receive_channels("receive_channels");

    traffic_channels.init(
        9,
        [](const char* name, std::size_t) {
            return new sc_core::sc_fifo<noc::Flit>(name, 16);
        }
    );

    receive_channels.init(
        9,
        [](const char* name, std::size_t) {
            return new sc_core::sc_fifo<noc::Flit>(name, 16);
        }
    );

    for (int pe = 0; pe < 9; ++pe) {
        noc_system.traffic_in[pe](traffic_channels[pe]);
        noc_system.received_out[pe](receive_channels[pe]);
    }

    std::cout
        << "Routing mode : " << mode_arg << "\n"
        << "Source       : R" << source << "\n"
        << "Destination  : R" << destination << "\n"
        << "Packet ID    : " << PACKET_ID << "\n"
        << "Packet flits : " << PACKET_FLITS << "\n";

    // Reset the complete SystemC NoC.
    reset.write(true);

    sc_core::sc_start(
        sc_core::sc_time(30, sc_core::SC_NS)
    );

    reset.write(false);

    // Inject target packet.

    for (unsigned seq = 0; seq < PACKET_FLITS; ++seq) {

        noc::FlitType type = noc::FlitType::BODY;

        if (seq == 0) {
            type = noc::FlitType::HEAD;
        }
        else if (seq == PACKET_FLITS - 1) {
            type = noc::FlitType::TAIL;
        }

        const uint32_t payload =
            0xA5000000u | (seq & 0xFFu);

        traffic_channels[source].write(
            noc::make_flit(
                type,
                PACKET_ID,
                static_cast<uint8_t>(source),
                static_cast<uint8_t>(destination),
                static_cast<uint8_t>(seq),
                noc::QoS::NORMAL,
                payload
            )
        );
    }

    // Allow packet transfer and credit processing.
    sc_core::sc_start(
        sc_core::sc_time(20000, sc_core::SC_NS)
    );

    // Collect destination packet.

    std::vector<noc::Flit> received;

    noc::Flit flit{};

    while (receive_channels[destination].nb_read(flit)) {
        received.push_back(flit);
    }

    std::cout
        << "\n[PACKET RECEPTION]\n"
        << "Received flits: "
        << received.size()
        << "/" << PACKET_FLITS << "\n";

    bool packet_ok = received.size() == PACKET_FLITS;

    for (std::size_t i = 0; i < received.size(); ++i) {

        const bool within_expected_length = i < PACKET_FLITS;
        const noc::FlitType expected_type =
            !within_expected_length
                ? noc::FlitType::INVALID
                : (i == 0)
                    ? noc::FlitType::HEAD
                    : (i == PACKET_FLITS - 1)
                        ? noc::FlitType::TAIL
                        : noc::FlitType::BODY;

        const uint32_t expected_payload =
            0xA5000000u | static_cast<uint32_t>(i & 0xFFu);

        const bool valid_encoding =
            noc::is_valid_flit(received[i]);

        const bool metadata_ok =
            noc::get_packet_id(received[i]) == PACKET_ID &&
            noc::get_source(received[i]) == source &&
            noc::get_destination(received[i]) == destination &&
            noc::get_sequence(received[i]) == i;

        const bool type_ok =
            within_expected_length &&
            noc::get_flit_type(received[i]) == expected_type;

        const bool payload_ok =
            within_expected_length &&
            noc::get_payload(received[i]) == expected_payload;

        const bool qos_ok =
            noc::get_qos(received[i]) == noc::QoS::NORMAL;

        const bool valid =
            within_expected_length &&
            valid_encoding &&
            metadata_ok &&
            type_ok &&
            payload_ok &&
            qos_ok;

        packet_ok = packet_ok && valid;

        std::cout
            << "  flit[" << i << "]"
            << " type="
            << noc::flit_type_to_string(
                   noc::get_flit_type(received[i])
               )
            << " expected_type="
            << noc::flit_type_to_string(expected_type)
            << " seq="
            << static_cast<unsigned>(
                   noc::get_sequence(received[i])
               )
            << " payload=0x"
            << std::hex << noc::get_payload(received[i])
            << " expected_payload=0x" << expected_payload
            << std::dec
            << " qos="
            << static_cast<unsigned>(noc::get_qos(received[i]))
            << " checks={encoding:" << (valid_encoding ? "PASS" : "FAIL")
            << ",metadata:" << (metadata_ok ? "PASS" : "FAIL")
            << ",type:" << (type_ok ? "PASS" : "FAIL")
            << ",payload:" << (payload_ok ? "PASS" : "FAIL")
            << ",qos:" << (qos_ok ? "PASS" : "FAIL")
            << "} integrity=" << (valid ? "PASS" : "FAIL")
            << "\n";
    }

    if (received.size() != PACKET_FLITS) {
        std::cout
            << "[PACKET LENGTH ERROR] Expected " << PACKET_FLITS
            << " flits, received " << received.size() << ".\n";
    }

    // Collect target packet routing trace.

    std::vector<noc::RoutingDecisionTrace> trace;

    for (int router = 0; router < 9; ++router) {

        const auto& local_trace =
            noc_system.get_router_routing_trace(router);

        for (const auto& entry : local_trace) {

            if (entry.packet_id == PACKET_ID) {
                trace.push_back(entry);
            }
        }
    }

    std::sort(
        trace.begin(),
        trace.end(),
        [](const auto& a, const auto& b) {
            if (a.cycle != b.cycle) {
                return a.cycle < b.cycle;
            }

            return a.router_id < b.router_id;
        }
    );

    std::cout
        << "\n[COMMITTED HEAD ROUTING DECISIONS]\n";

    for (const auto& entry : trace) {

        const int next_router =
            (entry.output_port == noc::Port::LOCAL)
                ? -1
                : neighbor_for(
                    entry.router_id,
                    entry.output_port
                );

        std::cout
            << "  cycle=" << entry.cycle
            << " packet=" << entry.packet_id
            << " router=R" << entry.router_id
            << " input=" << port_name(entry.input_port)
            << " candidates={"
            << candidate_list(entry.legal_candidates)
            << "}"
            << " credits={"
            << credit_list(entry.available_credits)
            << "}"
            << " selected="
            << port_name(entry.output_port)
            << " next=";

        if (next_router >= 0) {
            std::cout << "R" << next_router;
        }
        else {
            std::cout << "PE(destination)";
        }

        std::cout
            << " reason="
            << (entry.credit_override
                    ? "credit-based choice changed priority"
                    : (entry.adaptive_alternative
                           ? "adaptive alternative"
                           : "XY-equivalent/tie-priority"))
            << "\n";
    }

    // Verify route continuity.

    bool path_ok = !trace.empty();

    if (path_ok) {

        path_ok =
            trace.front().router_id == source &&
            trace.front().input_port == noc::Port::LOCAL;

        for (std::size_t i = 1; i < trace.size(); ++i) {

            const auto& previous = trace[i - 1];
            const auto& current = trace[i];

            const int expected_router =
                neighbor_for(
                    previous.router_id,
                    previous.output_port
                );

            path_ok =
                path_ok &&
                expected_router == current.router_id &&
                current.input_port ==
                    opposite_port(previous.output_port);
        }

        path_ok =
            path_ok &&
            trace.back().router_id == destination &&
            trace.back().output_port == noc::Port::LOCAL;
    }

    // Protocol error checks.

    unsigned router_errors = 0;
    unsigned pe_errors = 0;

    for (int i = 0; i < 9; ++i) {

        router_errors +=
            noc_system.get_router_protocol_errors(i);

        pe_errors +=
            noc_system.get_pe_protocol_errors(i);
    }

    // Latency verification.

    const auto& latency =
        noc_system.get_packet_latency_monitor();

    const auto latency_report =
        latency.get_report(CLOCK_PERIOD_NS);

    const bool latency_ok =
        latency_report.passed &&
        latency_report.completed_samples == 1;

    std::cout
        << "\n[END-TO-END VERIFICATION SUMMARY]\n"
        << "Packet integrity : "
        << (packet_ok ? "PASS" : "FAIL") << "\n"
        << "HEAD route trace : "
        << (path_ok ? "PASS" : "FAIL")
        << " (" << trace.size()
        << " committed decisions)\n"
        << "Router errors    : "
        << router_errors << "\n"
        << "PE errors        : "
        << pe_errors << "\n"
        << "Latency samples  : "
        << latency_report.completed_samples << "\n"
        << "Latency monitor  : "
        << (latency_ok ? "PASS" : "FAIL") << "\n";

    const bool pass =
        packet_ok &&
        path_ok &&
        router_errors == 0 &&
        pe_errors == 0 &&
        latency_ok;

    std::cout
        << "\nTEST 2: "
        << (pass ? "PASS" : "FAIL")
        << "\n";

    return pass;
}

} // namespace

// MAIN

int entry(int argc, char* argv[])
{
    if (argc < 2 || argc > 5) {

        std::cerr
            << "Usage: " << argv[0]
            << " <xy|west_first> [source 0..8]"
            << " [destination 0..8] [congestion]\n";

        return 2;
    }

    const std::string mode_arg = argv[1];

    noc::RoutingMode mode;

    if (mode_arg == "xy") {
        mode = noc::RoutingMode::XY;
    }
    else if (mode_arg == "west_first") {
        mode = noc::RoutingMode::WEST_FIRST;
    }
    else {
        std::cerr
            << "Invalid routing mode. Use xy or west_first.\n";

        return 2;
    }

    const int source =
        (argc >= 3) ? std::atoi(argv[2]) : 6;

    const int destination =
        (argc >= 4) ? std::atoi(argv[3]) : 4;

    if (source < 0 || source >= 9 ||
        destination < 0 || destination >= 9) {

        std::cerr
            << "Invalid source/destination router IDs.\n";

        return 2;
    }

    if (argc == 5 && std::string(argv[4]) != "congestion") {

        std::cerr
            << "Invalid fourth argument. Use congestion.\n";

        return 2;
    }

    std::cout
        << "============================================================\n"
        << "3x3 MESH NoC - FINAL DETERMINISTIC ROUTING DEMONSTRATION\n"
        << "Routing mode: " << mode_arg << "\n"
        << "Source      : R" << source << "\n"
        << "Destination : R" << destination << "\n"
        << "============================================================\n";

    // TEST 1: Independent West-First router-level congestion fallback.
    // This test always uses WEST_FIRST; the selected command-line mode
    // applies to TEST 2, the end-to-end SystemC packet test.
    const bool west_first_congestion_pass =
        run_west_first_congestion_test();

    // TEST 2: End-to-end SystemC packet transfer.
    const bool end_to_end_pass =
        run_end_to_end_test(
            mode_arg,
            mode,
            source,
            destination
        );

    // FINAL PROJECT VERIFICATION RESULT

    const bool overall_pass =
        west_first_congestion_pass && end_to_end_pass;

    std::cout
        << "\n============================================================\n"
        << "FINAL VERIFICATION SUMMARY\n"
        << "============================================================\n"
        << "West-First congestion test: "
        << (west_first_congestion_pass ? "PASS" : "FAIL") << "\n"
        << "End-to-end packet test: "
        << (end_to_end_pass ? "PASS" : "FAIL") << "\n"
        << "============================================================\n"
        << "DETERMINISTIC ROUTING DEMO: "
        << (overall_pass ? "PASS" : "FAIL")
        << "\n"
        << "============================================================\n";

    return overall_pass ? 0 : 1;
}
} // namespace case_deterministic_routing_demo

// Original test source: src/fifo_test.cpp
namespace case_fifo_test {

using namespace noc;

int tests_passed = 0;
int tests_failed = 0;

// Test checking function

void check(bool condition, const char* description)
{
    if (condition) {
        std::cout << "[PASS] " << description << '\n';
        ++tests_passed;
    }
    else {
        std::cout << "[FAIL] " << description << '\n';
        ++tests_failed;
    }
}

// Generate a test flit

Flit create_test_flit(uint16_t packet_id, uint8_t sequence)
{
    FlitType type = (sequence == 0)
        ? FlitType::HEAD
        : FlitType::BODY;

    return make_flit(
        type,
        packet_id,
        0,
        8,
        sequence,
        QoS::NORMAL,
        packet_id * 100 + sequence
    );
}

// Main testbench

int entry()
{
    std::cout << "\n====================================\n";
    std::cout << "        INPUT FIFO TESTBENCH\n";
    std::cout << "====================================\n\n";

    InputFIFO fifo;

    Flit A = create_test_flit(1, 0);
    Flit B = create_test_flit(2, 0);
    Flit C = create_test_flit(3, 0);
    Flit D = create_test_flit(4, 0);
    Flit E = create_test_flit(5, 0);

    // Test 1: Initial state
    check(fifo.empty(), "FIFO initially empty");
    check(!fifo.full(), "FIFO initially not full");
    check(fifo.size() == 0, "Initial occupancy is zero");
    check(fifo.capacity() == 4, "FIFO capacity is four");

    // Test 2: Enqueue four flits
    auto r1 = fifo.cycle(true, A, false);
    auto r2 = fifo.cycle(true, B, false);
    auto r3 = fifo.cycle(true, C, false);
    auto r4 = fifo.cycle(true, D, false);

    check(r1.push_accepted &&
          r2.push_accepted &&
          r3.push_accepted &&
          r4.push_accepted,
          "Four enqueue operations accepted");

    check(fifo.full(), "FIFO becomes full");
    check(fifo.size() == 4, "Occupancy reaches four");

    // Test 3: Overflow prevention
    auto r5 = fifo.cycle(true, E, false);

    check(!r5.push_accepted,
          "Reject enqueue when FIFO is full");

    check(fifo.size() == 4,
          "Overflow does not change occupancy");

    // Test 4: FIFO ordering
    check(get_packet_id(fifo.front()) == 1,
          "First flit is A");

    auto p1 = fifo.cycle(false, Flit{}, true);

    check(p1.pop_accepted &&
          get_packet_id(p1.popped_flit) == 1,
          "First dequeue returns A");

    auto p2 = fifo.cycle(false, Flit{}, true);

    check(p2.pop_accepted &&
          get_packet_id(p2.popped_flit) == 2,
          "Second dequeue returns B");

    check(fifo.size() == 2,
          "Occupancy decreases after dequeue");

    // Test 5: Underflow prevention
    fifo.cycle(false, Flit{}, true);
    fifo.cycle(false, Flit{}, true);

    check(fifo.empty(), "FIFO becomes empty");

    auto p3 = fifo.cycle(false, Flit{}, true);

    check(!p3.pop_accepted,
          "Reject dequeue when FIFO is empty");

    check(fifo.size() == 0,
          "Underflow does not change occupancy");

    // Test 6: Empty FIFO, simultaneous enqueue/dequeue
    auto simultaneous_empty =
        fifo.cycle(true, A, true);

    check(simultaneous_empty.push_accepted,
          "Accept enqueue when empty");

    check(!simultaneous_empty.pop_accepted,
          "Reject simultaneous dequeue when initially empty");

    check(fifo.size() == 1,
          "Occupancy becomes one");

    check(get_packet_id(fifo.front()) == 1,
          "Inserted flit remains available");

    // Test 7: Simultaneous enqueue/dequeue with data present
    auto simultaneous_normal =
        fifo.cycle(true, B, true);

    check(simultaneous_normal.push_accepted &&
          simultaneous_normal.pop_accepted,
          "Accept simultaneous enqueue and dequeue");

    check(get_packet_id(simultaneous_normal.popped_flit) == 1,
          "Simultaneous dequeue returns old head");

    check(fifo.size() == 1,
          "Occupancy unchanged after simultaneous operations");

    check(get_packet_id(fifo.front()) == 2,
          "New flit becomes the FIFO head");

    // Test 8: Full FIFO, simultaneous enqueue/dequeue
    fifo.reset();

    fifo.cycle(true, A, false);
    fifo.cycle(true, B, false);
    fifo.cycle(true, C, false);
    fifo.cycle(true, D, false);

    auto simultaneous_full =
        fifo.cycle(true, E, true);

    check(simultaneous_full.push_accepted &&
          simultaneous_full.pop_accepted,
          "Accept simultaneous operations when FIFO is full");

    check(get_packet_id(simultaneous_full.popped_flit) == 1,
          "Full FIFO dequeue returns oldest flit");

    check(fifo.size() == 4,
          "Full FIFO occupancy remains four");

    check(get_packet_id(fifo.front()) == 2,
          "Correct next head after full FIFO replacement");

    // Test 9: Circular pointer wraparound
    auto wrap1 = fifo.cycle(false, Flit{}, true);
    auto wrap2 = fifo.cycle(false, Flit{}, true);
    auto wrap3 = fifo.cycle(false, Flit{}, true);

    check(wrap1.pop_accepted &&
          wrap2.pop_accepted &&
          wrap3.pop_accepted,
          "Dequeue operations after pointer wraparound");

    auto wrap_push = fifo.cycle(true, E, false);

    check(wrap_push.push_accepted,
          "Enqueue succeeds after pointer wraparound");

    check(get_packet_id(fifo.front()) == 5,
          "Correct data after pointer wraparound");

    // Test 10: Reset
    fifo.reset();

    check(fifo.empty(), "Reset empties FIFO");
    check(fifo.size() == 0, "Reset clears occupancy");
    check(!fifo.full(), "FIFO not full after reset");

    // Test 11: Front access on empty FIFO
    bool exception_caught = false;

    try {
        fifo.front();
    }
    catch (const std::underflow_error&) {
        exception_caught = true;
    }

    check(exception_caught,
          "Reject front access on empty FIFO");

    // Final test summary

    std::cout << "\n====================================\n";
    std::cout << "TEST SUMMARY\n";
    std::cout << "====================================\n";

    std::cout << "Tests passed : " << tests_passed << '\n';
    std::cout << "Tests failed : " << tests_failed << '\n';

    if (tests_failed == 0)
        std::cout << "\nRESULT: ALL TESTS PASSED\n";
    else
        std::cout << "\nRESULT: TEST FAILURE\n";

    std::cout << "====================================\n";

    return (tests_failed == 0) ? 0 : 1;
}

} // namespace case_fifo_test

// Original test source: src/flit_test.cpp
namespace case_flit_test {

using namespace noc;

int tests_passed = 0;
int tests_failed = 0;

void check(bool condition, const std::string& description)
{
    if (condition) {
        std::cout << "[PASS] " << description << '\n';
        ++tests_passed;
    }
    else {
        std::cout << "[FAIL] " << description << '\n';
        ++tests_failed;
    }
}

int entry()
{
    std::cout << "\n====================================\n";
    std::cout << "       72-BIT FLIT TESTBENCH\n";
    std::cout << "====================================\n\n";

    // Test 1: HEAD flit
    Flit head = make_flit(
        FlitType::HEAD, 100, 0, 8, 0,
        QoS::NORMAL, 0x12345678
    );

    check(is_valid_flit(head), "HEAD flit is valid");
    check(get_flit_type(head) == FlitType::HEAD,
          "HEAD type extraction");
    check(get_packet_id(head) == 100,
          "HEAD packet ID extraction");
    check(get_source(head) == 0,
          "HEAD source extraction");
    check(get_destination(head) == 8,
          "HEAD destination extraction");
    check(get_sequence(head) == 0,
          "HEAD sequence extraction");
    check(get_qos(head) == QoS::NORMAL,
          "HEAD QoS extraction");
    check(get_payload(head) == 0x12345678,
          "HEAD payload extraction");

    // Test 2: BODY flit
    Flit body = make_flit(
        FlitType::BODY, 200, 3, 6, 1,
        QoS::HIGH, 0xABCDEF12
    );

    check(is_valid_flit(body), "BODY flit is valid");
    check(get_flit_type(body) == FlitType::BODY,
          "BODY type extraction");
    check(get_packet_id(body) == 200,
          "BODY packet ID extraction");
    check(get_source(body) == 3,
          "BODY source extraction");
    check(get_destination(body) == 6,
          "BODY destination extraction");
    check(get_sequence(body) == 1,
          "BODY sequence extraction");
    check(get_qos(body) == QoS::HIGH,
          "BODY QoS extraction");
    check(get_payload(body) == 0xABCDEF12,
          "BODY payload extraction");

    // Test 3: TAIL flit
    Flit tail = make_flit(
        FlitType::TAIL, 300, 8, 0, 7,
        QoS::CRITICAL, 0xFFFFFFFF
    );

    check(is_valid_flit(tail), "TAIL flit is valid");
    check(get_flit_type(tail) == FlitType::TAIL,
          "TAIL type extraction");
    check(get_sequence(tail) == 7,
          "TAIL sequence extraction");
    check(get_qos(tail) == QoS::CRITICAL,
          "TAIL QoS extraction");
    check(get_payload(tail) == 0xFFFFFFFF,
          "Maximum payload extraction");

    // Test 4: Maximum field values
    Flit maximum = make_flit(
        FlitType::HEAD, 65535, 8, 8, 0,
        QoS::CRITICAL, 0xFFFFFFFF
    );

    check(get_packet_id(maximum) == 65535,
          "Maximum packet ID");
    check(get_source(maximum) == 8,
          "Maximum source router ID");
    check(get_destination(maximum) == 8,
          "Maximum destination router ID");

    // Test 5: Invalid inputs
    bool exception_caught = false;

    try {
        make_flit(FlitType::HEAD, 1, 9, 0, 0,
                  QoS::NORMAL, 0);
    }
    catch (const std::invalid_argument&) {
        exception_caught = true;
    }

    check(exception_caught, "Reject invalid source router ID");

    exception_caught = false;

    try {
        make_flit(FlitType::HEAD, 1, 0, 9, 0,
                  QoS::NORMAL, 0);
    }
    catch (const std::invalid_argument&) {
        exception_caught = true;
    }

    check(exception_caught, "Reject invalid destination router ID");

    exception_caught = false;

    try {
        make_flit(FlitType::HEAD, 1, 0, 1, 1,
                  QoS::NORMAL, 0);
    }
    catch (const std::invalid_argument&) {
        exception_caught = true;
    }

    check(exception_caught, "Reject HEAD with nonzero sequence");

    exception_caught = false;

    try {
        make_flit(FlitType::BODY, 1, 0, 1, 0,
                  QoS::NORMAL, 0);
    }
    catch (const std::invalid_argument&) {
        exception_caught = true;
    }

    check(exception_caught, "Reject BODY with zero sequence");

    exception_caught = false;

    try {
        make_flit(static_cast<FlitType>(3), 1, 0, 1, 0,
                  QoS::NORMAL, 0);
    }
    catch (const std::invalid_argument&) {
        exception_caught = true;
    }

    check(exception_caught, "Reject invalid flit type");

    // Test 6: Corrupt reserved bits
    Flit corrupted = head;
    set_field(corrupted, 0, 4, 1);

    check(!is_valid_flit(corrupted),
          "Reject flit with nonzero reserved bits");

    // Test 7: Check that fields do not overlap
    check(get_packet_id(head) == 100 &&
          get_source(head) == 0 &&
          get_destination(head) == 8 &&
          get_sequence(head) == 0,
          "Verify field isolation");

    // Final result
    std::cout << "\n====================================\n";
    std::cout << "TEST SUMMARY\n";
    std::cout << "====================================\n";
    std::cout << "Tests passed : " << tests_passed << '\n';
    std::cout << "Tests failed : " << tests_failed << '\n';

    if (tests_failed == 0)
        std::cout << "\nRESULT: ALL TESTS PASSED\n";
    else
        std::cout << "\nRESULT: TEST FAILURE\n";

    std::cout << "====================================\n";

    return (tests_failed == 0) ? 0 : 1;
}

} // namespace case_flit_test

// Original test source: src/processing_element_test.cpp
namespace case_processing_element_test {

using namespace sc_core;
using namespace noc;

int entry(int argc, char* argv[])
{
    std::cout << "\n====================================\n";
    std::cout << " PROCESSING ELEMENT TEST\n";
    std::cout << "====================================\n\n";

    sc_clock clk("clk", 10, SC_NS);
    sc_signal<bool> reset("reset");

    // PE interfaces
    sc_fifo<Flit> traffic_in("traffic_in", 8);
    sc_fifo<Flit> received_out("received_out", 1);

    sc_fifo<Flit> router_tx("router_tx", 8);
    sc_fifo<Flit> router_rx("router_rx", 8);

    sc_fifo<unsigned> router_tx_credit("router_tx_credit", 8);
    sc_fifo<unsigned> router_rx_credit("router_rx_credit", 8);

    ProcessingElement pe("pe", 0, nullptr); // Current header constructor; same endpoint checks.

    pe.clk(clk);
    pe.reset(reset);

    pe.traffic_in(traffic_in);
    pe.received_out(received_out);

    pe.router_tx(router_tx);
    pe.router_rx(router_rx);

    pe.router_tx_credit(router_tx_credit);
    pe.router_rx_credit(router_rx_credit);

    // Apply reset
    reset.write(true);
    sc_start(20, SC_NS);

    reset.write(false);
    sc_start(10, SC_NS);

    bool all_passed = true;

    // Test 1: Initial credits
    std::cout << "[TEST 1] Initial credits\n";

    if (pe.get_available_tx_credits() == 4)
    {
        std::cout << "[PASS] Initial credits = 4\n";
    }
    else
    {
        std::cout << "[FAIL] Incorrect initial credits\n";
        all_passed = false;
    }

    // Test 2: Transmit four flits
    std::cout << "\n[TEST 2] Flit transmission\n";

    Flit tx_flits[4] =
    {
        Flit{0x1001, 0x01},
        Flit{0x1002, 0x02},
        Flit{0x1003, 0x03},
        Flit{0x1004, 0x04}
    };

    for (const auto& flit : tx_flits)
    {
        traffic_in.write(flit);
    }

    sc_start(60, SC_NS);

    bool tx_integrity = true;

    for (int i = 0; i < 4; i++)
    {
        Flit received{};

        if (!router_tx.nb_read(received))
        {
            tx_integrity = false;
            break;
        }

        if (received.lower != tx_flits[i].lower ||
            received.upper != tx_flits[i].upper)
        {
            tx_integrity = false;
        }
    }

    if (tx_integrity &&
        pe.get_transmitted_flits() == 4)
    {
        std::cout << "[PASS] Four flits transmitted correctly\n";
    }
    else
    {
        std::cout << "[FAIL] Transmission or data integrity error\n";
        all_passed = false;
    }

    if (pe.get_available_tx_credits() == 0)
    {
        std::cout << "[PASS] Injection credits exhausted correctly\n";
    }
    else
    {
        std::cout << "[FAIL] Incorrect credit consumption\n";
        all_passed = false;
    }

    // Test 3: Transmission blocked without credits
    std::cout << "\n[TEST 3] Injection backpressure\n";

    traffic_in.write(Flit{0x2001, 0x05});

    sc_start(20, SC_NS);

    if (router_tx.num_available() == 0 &&
        pe.has_pending_tx())
    {
        std::cout << "[PASS] Transmission blocked at zero credits\n";
    }
    else
    {
        std::cout << "[FAIL] Injection backpressure error\n";
        all_passed = false;
    }

    // Return one injection credit
    router_tx_credit.write(1);

    sc_start(20, SC_NS);

    Flit extra_flit{};

    if (router_tx.nb_read(extra_flit) &&
        extra_flit.lower == 0x2001)
    {
        std::cout << "[PASS] Transmission resumed after credit return\n";
    }
    else
    {
        std::cout << "[FAIL] Transmission did not resume\n";
        all_passed = false;
    }

    // Test 4: Receive a flit
    std::cout << "\n[TEST 4] Flit reception\n";

    Flit rx_flit{0x3001, 0x07};
    router_rx.write(rx_flit);

    sc_start(20, SC_NS);

    Flit delivered{};

    if (received_out.nb_read(delivered) &&
        delivered.lower == rx_flit.lower &&
        delivered.upper == rx_flit.upper)
    {
        std::cout << "[PASS] Received flit delivered correctly\n";
    }
    else
    {
        std::cout << "[FAIL] Receive data integrity error\n";
        all_passed = false;
    }

    // Allow the PE to send the returned receive credit
    sc_start(20, SC_NS);

    unsigned returned_credit = 0;

    if (router_rx_credit.nb_read(returned_credit) &&
        returned_credit == 1)
    {
        std::cout << "[PASS] Receive credit returned correctly\n";
    }
    else
    {
        std::cout << "[FAIL] Receive credit return error\n";
        all_passed = false;
    }

    // Test 5: Receive backpressure
    std::cout << "\n[TEST 5] Receive backpressure\n";

    Flit rx_flit_1{0x4001, 0x08};
    Flit rx_flit_2{0x4002, 0x09};

    // Fill the consumer FIFO
    router_rx.write(rx_flit_1);
    sc_start(20, SC_NS);

    // Leave received_out full, then inject another flit
    router_rx.write(rx_flit_2);
    sc_start(20, SC_NS);

    if (pe.has_pending_rx())
    {
        std::cout << "[PASS] PE retained flit under receive backpressure\n";
    }
    else
    {
        std::cout << "[FAIL] Receive backpressure was not retained\n";
        all_passed = false;
    }

    // Final status
    std::cout << "\n--- PE Statistics ---\n";
    std::cout << "Transmitted flits: "
              << pe.get_transmitted_flits() << "\n";

    std::cout << "Received flits: "
              << pe.get_received_flits() << "\n";

    std::cout << "Available TX credits: "
              << pe.get_available_tx_credits() << "/4\n";

    std::cout << "Protocol errors: "
              << pe.get_protocol_error_count() << "\n";

    if (pe.get_protocol_error_count() != 0)
    {
        all_passed = false;
    }

    std::cout << "\n====================================\n";

    if (all_passed)
    {
        std::cout << " PROCESSING ELEMENT TEST: PASS\n";
    }
    else
    {
        std::cout << " PROCESSING ELEMENT TEST: FAIL\n";
    }

    std::cout << "====================================\n";

    return all_passed ? 0 : 1;
}

} // namespace case_processing_element_test

// Original test source: src/reservation_test.cpp
namespace case_reservation_test {

using namespace noc;

int passed = 0;
int failed = 0;

void expect(bool condition, const std::string& test_name) {

    if (condition) {
        std::cout << "[PASS] " << test_name << '\n';
        passed++;
    }
    else {
        std::cout << "[FAIL] " << test_name << '\n';
        failed++;
    }
}

int entry() {

    std::cout << "\n====================================\n";
    std::cout << "  OUTPUT RESERVATION TESTS\n";
    std::cout << "====================================\n\n";

    OutputReservationTable table;

    // GROUP 1: INITIAL STATE

    expect(
        table.is_free(2),
        "EAST output initially free");

    expect(
        !table.is_reserved(2),
        "EAST output initially unreserved");

    expect(
        table.can_start_head(2),
        "HEAD can start on free output");

    expect(
        !table.can_continue_packet(2, 0, 100),
        "BODY cannot continue without reservation");

    // GROUP 2: HEAD ACQUIRES OUTPUT

    // Input LOCAL (0), packet ID 100, EAST output (2).
    expect(
        table.acquire(2, 0, 100),
        "HEAD successfully acquires EAST output");

    expect(
        table.is_reserved(2),
        "EAST output becomes reserved");

    expect(
        !table.is_free(2),
        "EAST output is no longer free");

    expect(
        table.is_owner(2, 0, 100),
        "Correct input and packet own EAST output");

    // GROUP 3: EXCLUSIVE OWNERSHIP

    expect(
        !table.can_start_head(2),
        "Another HEAD cannot start on reserved output");

    expect(
        !table.acquire(2, 1, 200),
        "Another input cannot acquire reserved output");

    expect(
        !table.can_continue_packet(2, 1, 200),
        "Different input cannot continue reserved packet");

    expect(
        !table.can_continue_packet(2, 0, 200),
        "Same input with wrong packet ID cannot continue");

    // GROUP 4: BODY AND TAIL CONTINUATION

    expect(
        table.can_continue_packet(2, 0, 100),
        "Correct BODY can continue using reservation");

    expect(
        table.can_continue_packet(2, 0, 100),
        "Correct TAIL can use reservation before transfer");

    expect(
        table.is_reserved(2),
        "Reservation remains active before TAIL transfer");

    // GROUP 5: RELEASE AFTER TAIL

    expect(
        table.release(2, 0, 100),
        "Matching TAIL releases EAST output");

    expect(
        table.is_free(2),
        "EAST output becomes free after release");

    expect(
        !table.is_reserved(2),
        "EAST output is no longer reserved");

    expect(
        !table.is_owner(2, 0, 100),
        "Previous packet no longer owns EAST output");

    // GROUP 6: INCORRECT RELEASE

    expect(
        table.acquire(2, 1, 200),
        "Second packet acquires EAST output");

    expect(
        !table.release(2, 0, 200),
        "Wrong input cannot release reservation");

    expect(
        !table.release(2, 1, 201),
        "Wrong packet ID cannot release reservation");

    expect(
        table.is_owner(2, 1, 200),
        "Reservation remains after incorrect release");

    expect(
        table.release(2, 1, 200),
        "Correct owner successfully releases reservation");

    // GROUP 7: INDEPENDENT OUTPUT RESERVATIONS

    expect(
        table.acquire(0, 0, 300),
        "LOCAL output independently acquired");

    expect(
        table.acquire(1, 1, 301),
        "NORTH output independently acquired");

    expect(
        table.acquire(2, 2, 302),
        "EAST output independently acquired");

    expect(
        table.acquire(3, 3, 303),
        "SOUTH output independently acquired");

    expect(
        table.acquire(4, 4, 304),
        "WEST output independently acquired");

    expect(
        table.is_reserved(0) &&
        table.is_reserved(1) &&
        table.is_reserved(2) &&
        table.is_reserved(3) &&
        table.is_reserved(4),
        "All five output reservations coexist");

    // GROUP 8: INVALID INDICES

    expect(
        !table.acquire(5, 0, 400),
        "Invalid output index rejected");

    expect(
        !table.acquire(0, 5, 400),
        "Invalid input index rejected");

    expect(
        !table.release(5, 0, 300),
        "Invalid output release rejected");

    expect(
        !table.is_reserved(5),
        "Invalid output is not reported reserved");

    // GROUP 9: RESET

    table.reset();

    expect(
        !table.is_reserved(0) &&
        !table.is_reserved(1) &&
        !table.is_reserved(2) &&
        !table.is_reserved(3) &&
        !table.is_reserved(4),
        "Reset clears all output reservations");

    expect(
        table.can_start_head(2),
        "HEAD can start after reset");

    // TEST SUMMARY

    std::cout << "\n====================================\n";
    std::cout << "          TEST SUMMARY\n";
    std::cout << "====================================\n";

    std::cout << "Passed : " << passed << '\n';
    std::cout << "Failed : " << failed << '\n';
    std::cout << "Total  : " << passed + failed << '\n';

    if (failed == 0) {
        std::cout << "\nALL RESERVATION TESTS PASSED!\n";
    }
    else {
        std::cout << "\nSOME RESERVATION TESTS FAILED!\n";
    }

    return (failed == 0) ? 0 : 1;
}

} // namespace case_reservation_test

// Original test source: src/router_adaptive_test.cpp
namespace case_router_adaptive_test {

using namespace noc;

int passed = 0;
int failed = 0;

void check(bool condition, const std::string& name)
{
    if (condition) {
        ++passed;
        std::cout << "[PASS] " << name << '\n';
    } else {
        ++failed;
        std::cout << "[FAIL] " << name << '\n';
    }
}

Flit create_test_flit(
    FlitType type,
    uint16_t packet_id,
    uint8_t source,
    uint8_t destination,
    uint8_t sequence)
{
    return make_flit(
        type,
        packet_id,
        source,
        destination,
        sequence,
        QoS::NORMAL,
        0x12345678
    );
}

// Submit one flit and execute the ingress cycle.
// The following tick performs forwarding if eligible.
RouterCore::CycleResult inject_and_forward(
    RouterCore& router,
    Port input,
    const Flit& flit)
{
    if (!router.offer_flit(input, flit)) {
        throw std::runtime_error(
            "Router rejected test flit");
    }

    router.tick();

    return router.tick();
}

// Send a complete two-flit packet from R4 to R5.
// Both flits use the EAST output.
// No downstream dequeue is performed, so credits
// remain consumed in the downstream buffer accounting.
bool send_east_packet(
    RouterCore& router,
    uint16_t packet_id)
{
    const Flit head = create_test_flit(
        FlitType::HEAD,
        packet_id,
        4,
        5,
        0
    );

    const Flit tail = create_test_flit(
        FlitType::TAIL,
        packet_id,
        4,
        5,
        1
    );

    const auto head_result =
        inject_and_forward(router, Port::LOCAL, head);

    if (!head_result.output_valid[
            static_cast<std::size_t>(Port::EAST)])
    {
        return false;
    }

    const auto tail_result =
        inject_and_forward(router, Port::LOCAL, tail);

    if (!tail_result.output_valid[
            static_cast<std::size_t>(Port::EAST)])
    {
        return false;
    }

    return true;
}

int entry()
{
    std::cout << "\n====================================\n";
    std::cout << "  ADAPTIVE ROUTING TESTS\n";
    std::cout << "====================================\n\n";

    // TEST 1: EQUAL-CREDIT TIE BREAKING

    // R4 = (1,1), R8 = (2,2).
    // West-First routing provides EAST and NORTH candidates.
    // Both initially have four credits.
    // EAST must win the tie.

    RouterCore tie_router(
        4,
        RoutingMode::WEST_FIRST
    );

    check(
        tie_router.get_available_credits(Port::EAST) == 4 &&
        tie_router.get_available_credits(Port::NORTH) == 4,
        "EAST and NORTH initially have equal credits"
    );

    const Flit tie_head = create_test_flit(
        FlitType::HEAD,
        100,
        4,
        8,
        0
    );

    const auto tie_result =
        inject_and_forward(
            tie_router,
            Port::LOCAL,
            tie_head
        );

    check(
        tie_result.output_valid[
            static_cast<std::size_t>(Port::EAST)],
        "EAST wins equal-credit tie against NORTH"
    );

    check(
        !tie_result.output_valid[
            static_cast<std::size_t>(Port::NORTH)],
        "NORTH does not win equal-credit tie"
    );

    // TEST 2: HIGHEST-CREDIT CANDIDATE

    RouterCore adaptive_router(
        4,
        RoutingMode::WEST_FIRST
    );

    // Two packets, each with HEAD and TAIL,
    // consume all four EAST credits.
    check(
        send_east_packet(adaptive_router, 201),
        "First packet successfully forwarded EAST"
    );

    check(
        send_east_packet(adaptive_router, 202),
        "Second packet successfully forwarded EAST"
    );

    check(
        adaptive_router.get_available_credits(Port::EAST) == 0,
        "EAST credits exhausted"
    );

    check(
        adaptive_router.get_available_credits(Port::NORTH) == 4,
        "NORTH retains four credits"
    );

    // R4 -> R8 has EAST and NORTH as legal candidates.
    // EAST has zero credits; NORTH has four.
    // Adaptive routing must select NORTH.

    const Flit adaptive_head = create_test_flit(
        FlitType::HEAD,
        300,
        4,
        8,
        0
    );

    const auto adaptive_result =
        inject_and_forward(
            adaptive_router,
            Port::LOCAL,
            adaptive_head
        );

    check(
        adaptive_result.output_valid[
            static_cast<std::size_t>(Port::NORTH)],
        "Adaptive routing selects NORTH with more credits"
    );

    check(
        !adaptive_result.output_valid[
            static_cast<std::size_t>(Port::EAST)],
        "Adaptive routing avoids EAST with zero credits"
    );

    check(
        adaptive_router.is_output_reserved(Port::NORTH),
        "NORTH reservation acquired after HEAD transfer"
    );

    // SUMMARY

    std::cout << "\n====================================\n";
    std::cout << "          TEST SUMMARY\n";
    std::cout << "====================================\n";

    std::cout << "Passed : " << passed << '\n';
    std::cout << "Failed : " << failed << '\n';
    std::cout << "Total  : " << passed + failed << '\n';

    if (failed == 0) {
        std::cout << "\nALL ADAPTIVE ROUTING TESTS PASSED!\n";
    }

    return failed == 0 ? 0 : 1;
}

} // namespace case_router_adaptive_test

// Original test source: src/router_fifo_replacement_test.cpp
namespace case_router_fifo_replacement_test {

using namespace noc;

int passed = 0;
int failed = 0;

void check(bool condition, const std::string& name)
{
    if (condition) {
        ++passed;
        std::cout << "[PASS] " << name << '\n';
    } else {
        ++failed;
        std::cout << "[FAIL] " << name << '\n';
    }
}

Flit make_test_flit(
    FlitType type,
    uint16_t packet_id,
    uint8_t source,
    uint8_t destination,
    uint8_t sequence)
{
    return make_flit(
        type,
        packet_id,
        source,
        destination,
        sequence,
        QoS::NORMAL,
        0x12345678
    );
}

bool send_flit(
    RouterCore& router,
    const Flit& flit)
{
    if (!router.offer_flit(Port::LOCAL, flit)) {
        return false;
    }

    router.tick();                 // Ingress
    const auto result = router.tick(); // Forwarding

    return result.output_valid[
        static_cast<std::size_t>(Port::EAST)];
}

bool send_four_flit_packet(RouterCore& router)
{
    const Flit packet[] = {
        make_test_flit(FlitType::HEAD, 10, 4, 5, 0),
        make_test_flit(FlitType::BODY, 10, 4, 5, 1),
        make_test_flit(FlitType::BODY, 10, 4, 5, 2),
        make_test_flit(FlitType::TAIL, 10, 4, 5, 3)
    };

    for (const Flit& flit : packet) {
        if (!send_flit(router, flit)) {
            return false;
        }
    }

    // Allow the final transmitted flit to arrive
    // in the downstream FIFO.
    router.tick();

    return true;
}

int entry()
{
    std::cout << "\n====================================\n";
    std::cout << "  FULL FIFO REPLACEMENT TESTS\n";
    std::cout << "====================================\n\n";

    RouterCore router(4, RoutingMode::XY);

    // STEP 1: Exhaust EAST credits.

    check(
        send_four_flit_packet(router),
        "Four-flit packet successfully forwarded EAST"
    );

    check(
        router.get_available_credits(Port::EAST) == 0,
        "All EAST credits consumed"
    );

    // STEP 2: Fill LOCAL FIFO.

    const Flit waiting_packet[] = {
        make_test_flit(FlitType::HEAD, 20, 4, 5, 0),
        make_test_flit(FlitType::BODY, 20, 4, 5, 1),
        make_test_flit(FlitType::BODY, 20, 4, 5, 2),
        make_test_flit(FlitType::TAIL, 20, 4, 5, 3)
    };

    bool all_accepted = true;

    for (const Flit& flit : waiting_packet) {
        if (!router.offer_flit(Port::LOCAL, flit)) {
            all_accepted = false;
            break;
        }

        router.tick();
    }

    check(
        all_accepted,
        "Four waiting packet flits accepted"
    );

    check(
        router.get_fifo_occupancy(Port::LOCAL) == 4,
        "LOCAL FIFO reaches full capacity"
    );

    // No EAST credits are available, so the HEAD
    // remains at the front of the LOCAL FIFO.
    router.tick();

    check(
        router.get_fifo_occupancy(Port::LOCAL) == 4,
        "Blocked HEAD remains in full FIFO"
    );

    // STEP 3: Stage a replacement flit.

    const Flit replacement = make_test_flit(
        FlitType::HEAD,
        30,
        4,
        5,
        0
    );

    check(
        router.offer_flit(Port::LOCAL, replacement),
        "Replacement flit accepted into ingress staging"
    );

    // STEP 4: Return one EAST credit.

    check(
        router.notify_downstream_dequeue(Port::EAST),
        "Downstream dequeue notification accepted"
    );

    // First tick: downstream dequeue enters return pipeline.
    router.tick();

    check(
        router.get_available_credits(Port::EAST) == 0,
        "Credit not returned immediately"
    );

    // Second tick: registered credit return completes.
    router.tick();

    check(
        router.get_available_credits(Port::EAST) == 1,
        "One EAST credit restored"
    );

    // STEP 5: Simultaneous FIFO dequeue and enqueue.

    const auto replacement_result = router.tick();

    check(
        replacement_result.output_valid[
            static_cast<std::size_t>(Port::EAST)],
        "Waiting HEAD forwarded EAST"
    );

    check(
        replacement_result.input_accepted[
            static_cast<std::size_t>(Port::LOCAL)],
        "Replacement flit accepted in same tick"
    );

    check(
        router.get_fifo_occupancy(Port::LOCAL) == 4,
        "FIFO remains full after replacement"
    );

    // SUMMARY

    std::cout << "\n====================================\n";
    std::cout << "          TEST SUMMARY\n";
    std::cout << "====================================\n";

    std::cout << "Passed : " << passed << '\n';
    std::cout << "Failed : " << failed << '\n';
    std::cout << "Total  : " << passed + failed << '\n';

    if (failed == 0) {
        std::cout << "\nALL FIFO REPLACEMENT TESTS PASSED!\n";
    }

    return failed == 0 ? 0 : 1;
}

} // namespace case_router_fifo_replacement_test

// Original test source: src/router_reservation_test.cpp
namespace case_router_reservation_test {

using namespace noc;

int passed = 0;
int failed = 0;

void check(bool condition, const std::string& name)
{
    if (condition) {
        ++passed;
        std::cout << "[PASS] " << name << '\n';
    } else {
        ++failed;
        std::cout << "[FAIL] " << name << '\n';
    }
}

Flit make_test_flit(
    FlitType type,
    uint16_t packet_id,
    uint8_t source,
    uint8_t destination,
    uint8_t sequence)
{
    return make_flit(
        type,
        packet_id,
        source,
        destination,
        sequence,
        QoS::NORMAL,
        0x12345678
    );
}

int entry()
{
    std::cout << "\n====================================\n";
    std::cout << "  WORMHOLE RESERVATION TESTS\n";
    std::cout << "====================================\n\n";

    RouterCore router(4, RoutingMode::XY);

    const std::size_t EAST =
        static_cast<std::size_t>(Port::EAST);

    // STEP 1: First input sends HEAD.

    const Flit first_head = make_test_flit(
        FlitType::HEAD,
        100,
        4,
        5,
        0
    );

    check(
        router.offer_flit(Port::LOCAL, first_head),
        "First packet HEAD accepted at LOCAL"
    );

    router.tick();

    const auto head_result = router.tick();

    check(
        head_result.output_valid[EAST],
        "First packet HEAD forwarded EAST"
    );

    check(
        get_packet_id(head_result.output_flits[EAST]) == 100,
        "Correct first packet forwarded"
    );

    check(
        router.is_output_reserved(Port::EAST),
        "First packet acquires EAST reservation"
    );

    // STEP 2: Second input requests EAST while
    // the first packet still owns the reservation.

    const Flit first_body = make_test_flit(
        FlitType::BODY,
        100,
        4,
        5,
        1
    );

    const Flit second_head = make_test_flit(
        FlitType::HEAD,
        200,
        1,
        5,
        0
    );

    check(
        router.offer_flit(Port::LOCAL, first_body),
        "First packet BODY accepted at LOCAL"
    );

    check(
        router.offer_flit(Port::SOUTH, second_head),
        "Second packet HEAD accepted at SOUTH"
    );

    // Both flits enter their respective input FIFOs.
    router.tick();

    // The first packet owns EAST. Its BODY can proceed,
    // but the second packet must not take the output.
    const auto body_result = router.tick();

    check(
        body_result.output_valid[EAST],
        "First packet BODY forwarded EAST"
    );

    check(
        get_packet_id(body_result.output_flits[EAST]) == 100,
        "First packet retains EAST output ownership"
    );

    check(
        router.get_fifo_occupancy(Port::SOUTH) == 1,
        "Second packet remains buffered at SOUTH"
    );

    check(
        router.is_output_reserved(Port::EAST),
        "EAST reservation remains active after BODY"
    );

    // STEP 3: First packet sends TAIL.

    const Flit first_tail = make_test_flit(
        FlitType::TAIL,
        100,
        4,
        5,
        2
    );

    check(
        router.offer_flit(Port::LOCAL, first_tail),
        "First packet TAIL accepted at LOCAL"
    );

    router.tick();

    const auto tail_result = router.tick();

    check(
        tail_result.output_valid[EAST],
        "First packet TAIL forwarded EAST"
    );

    check(
        get_packet_id(tail_result.output_flits[EAST]) == 100,
        "Correct TAIL forwarded"
    );

    check(
        !router.is_output_reserved(Port::EAST),
        "EAST reservation released after TAIL"
    );

    check(
        router.get_fifo_occupancy(Port::SOUTH) == 1,
        "Second packet remains buffered until reservation release"
    );

    // STEP 4: Second packet now acquires EAST.

    const auto second_result = router.tick();

    check(
        second_result.output_valid[EAST],
        "Second packet forwarded after reservation release"
    );

    check(
        get_packet_id(second_result.output_flits[EAST]) == 200,
        "Second packet is the packet forwarded"
    );

    check(
        router.is_output_reserved(Port::EAST),
        "Second packet acquires EAST reservation"
    );

    // SUMMARY

    std::cout << "\n====================================\n";
    std::cout << "          TEST SUMMARY\n";
    std::cout << "====================================\n";

    std::cout << "Passed : " << passed << '\n';
    std::cout << "Failed : " << failed << '\n';
    std::cout << "Total  : " << passed + failed << '\n';

    if (failed == 0) {
        std::cout << "\nALL WORMHOLE RESERVATION TESTS PASSED!\n";
    }

    return failed == 0 ? 0 : 1;
}

} // namespace case_router_reservation_test

// Original test source: src/router_test.cpp
namespace case_router_test {

using namespace noc;

int passed = 0;
int failed = 0;

void check(bool condition, const char* test_name)
{
    if (condition) {
        std::cout << "[PASS] " << test_name << '\n';
        ++passed;
    } else {
        std::cout << "[FAIL] " << test_name << '\n';
        ++failed;
    }
}

Flit create_test_flit(
    FlitType type,
    uint16_t packet_id,
    uint8_t source,
    uint8_t destination,
    uint8_t sequence)
{
    return make_flit(
        type,
        packet_id,
        source,
        destination,
        sequence,
        QoS::NORMAL,
        0x12345678
    );
}

void test_reset()
{
    RouterCore router(4);

    check(router.get_router_id() == 4,
          "Router ID initialization");

    check(router.get_fifo_occupancy(Port::LOCAL) == 0,
          "Local FIFO empty after reset");

    check(router.get_available_credits(Port::EAST) == 4,
          "East output starts with four credits");

    check(!router.is_output_reserved(Port::EAST),
          "East output is initially unreserved");
}

void test_east_forwarding()
{
    RouterCore router(4, RoutingMode::XY);

    Flit head = create_test_flit(
        FlitType::HEAD, 1, 4, 5, 0
    );

    check(router.offer_flit(Port::LOCAL, head),
          "Accept HEAD at LOCAL input");

    auto cycle1 = router.tick();

    check(cycle1.input_accepted[
              static_cast<std::size_t>(Port::LOCAL)],
          "HEAD enters LOCAL FIFO");

    check(cycle1.transfer_count == 0,
          "No transfer in ingress cycle");

    auto cycle2 = router.tick();

    check(cycle2.transfer_count == 1,
          "One flit forwarded in next cycle");

    check(cycle2.output_valid[
              static_cast<std::size_t>(Port::EAST)],
          "East output becomes valid");

    check(get_packet_id(cycle2.output_flits[
              static_cast<std::size_t>(Port::EAST)]) == 1,
          "Correct packet reaches EAST output");

    check(router.is_output_reserved(Port::EAST),
          "HEAD acquires EAST reservation");
}

void test_wormhole_packet()
{
    RouterCore router(4, RoutingMode::XY);

    const auto head = create_test_flit(
        FlitType::HEAD, 10, 4, 5, 0
    );

    const auto body = create_test_flit(
        FlitType::BODY, 10, 4, 5, 1
    );

    const auto tail = create_test_flit(
        FlitType::TAIL, 10, 4, 5, 2
    );

    // HEAD
    router.offer_flit(Port::LOCAL, head);
    router.tick();
    auto head_result = router.tick();

    check(head_result.output_valid[
              static_cast<std::size_t>(Port::EAST)],
          "Packet HEAD forwarded EAST");

    check(router.is_output_reserved(Port::EAST),
          "Reservation held after HEAD");

    // BODY
    router.offer_flit(Port::LOCAL, body);
    router.tick();
    auto body_result = router.tick();

    check(body_result.output_valid[
              static_cast<std::size_t>(Port::EAST)],
          "Packet BODY forwarded EAST");

    check(router.is_output_reserved(Port::EAST),
          "Reservation retained after BODY");

    // TAIL
    router.offer_flit(Port::LOCAL, tail);
    router.tick();
    auto tail_result = router.tick();

    check(tail_result.output_valid[
              static_cast<std::size_t>(Port::EAST)],
          "Packet TAIL forwarded EAST");

    check(!router.is_output_reserved(Port::EAST),
          "Reservation released after TAIL");
}

void test_output_contention()
{
    RouterCore router(4, RoutingMode::XY);

    const auto local_head = create_test_flit(
        FlitType::HEAD, 20, 4, 5, 0
    );

    const auto south_head = create_test_flit(
        FlitType::HEAD, 21, 1, 5, 0
    );

    check(router.offer_flit(Port::LOCAL, local_head),
          "Accept first contending HEAD");

    check(router.offer_flit(Port::SOUTH, south_head),
          "Accept second contending HEAD");

    router.tick();

    auto result = router.tick();

    check(result.transfer_count == 1,
          "Only one transfer wins EAST contention");

    check(result.output_valid[
              static_cast<std::size_t>(Port::EAST)],
          "Contended EAST output is valid");

    check(router.is_output_reserved(Port::EAST),
          "Winning packet reserves EAST output");

    check(router.get_fifo_occupancy(Port::LOCAL) +
          router.get_fifo_occupancy(Port::SOUTH) == 1,
          "Losing input remains buffered");
}

int entry()
{
    std::cout << "\n===== ROUTER CORE TESTS =====\n\n";

    test_reset();
    test_east_forwarding();
    test_wormhole_packet();
    test_output_contention();

    std::cout << "\n===== TEST SUMMARY =====\n";
    std::cout << "Passed: " << passed << '\n';
    std::cout << "Failed: " << failed << '\n';

    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

} // namespace case_router_test

// Original test source: src/routing_test.cpp
namespace case_routing_test {

using namespace noc;

int passed = 0;
int failed = 0;

// TEST FUNCTION

void expect(bool condition, const std::string& test_name) {

    if (condition) {
        std::cout << "[PASS] " << test_name << '\n';
        passed++;
    }
    else {
        std::cout << "[FAIL] " << test_name << '\n';
        failed++;
    }
}

// Test a route that should have exactly one candidate.
void check_single_route(
    const RoutingResult& result,
    RouteStatus expected_status,
    Port expected_port,
    const std::string& test_name) {

    bool correct = (result.status == expected_status);

    if (expected_status == RouteStatus::SUCCESS) {

        correct = correct &&
                  result.candidate_count == 1 &&
                  result.contains(expected_port);
    }

    expect(correct, test_name);
}

// MAIN

int entry() {

    std::cout << "\n====================================\n";
    std::cout << "     3x3 MESH NoC ROUTING TESTS\n";
    std::cout << "====================================\n\n";

    // GROUP 1: COORDINATE CONVERSION

    Coordinates c{};

    expect(
        get_coordinates(0, c) && c.x == 0 && c.y == 0,
        "R0 coordinates");

    expect(
        get_coordinates(4, c) && c.x == 1 && c.y == 1,
        "R4 coordinates");

    expect(
        get_coordinates(8, c) && c.x == 2 && c.y == 2,
        "R8 coordinates");

    expect(
        !get_coordinates(9, c),
        "Invalid router ID rejected");

    expect(
        get_router_id(1, 2) == 7,
        "Coordinate to router ID conversion");

    expect(
        get_router_id(3, 0) == -1,
        "Invalid coordinate rejected");

    expect(
        get_router_id(0, 1) == 3,
        "R3 coordinate conversion");

    // GROUP 2: NEIGHBOUR CONNECTIVITY

    expect(
        get_neighbor(4, Port::NORTH) == 7,
        "R4 NORTH neighbour is R7");

    expect(
        get_neighbor(4, Port::EAST) == 5,
        "R4 EAST neighbour is R5");

    expect(
        get_neighbor(4, Port::SOUTH) == 1,
        "R4 SOUTH neighbour is R1");

    expect(
        get_neighbor(4, Port::WEST) == 3,
        "R4 WEST neighbour is R3");

    expect(
        get_neighbor(0, Port::WEST) == -1,
        "R0 has no WEST neighbour");

    expect(
        get_neighbor(8, Port::NORTH) == -1,
        "R8 has no NORTH neighbour");

    expect(
        get_neighbor(9, Port::EAST) == -1,
        "Invalid router has no neighbour");

    // GROUP 3: XY ROUTING

    // R0 -> R8: EAST first.
    check_single_route(
        compute_route(0, 8, Port::LOCAL, RoutingMode::XY),
        RouteStatus::SUCCESS,
        Port::EAST,
        "XY: R0 to R8 selects EAST first");

    // R2 -> R8: NORTH.
    check_single_route(
        compute_route(2, 8, Port::LOCAL, RoutingMode::XY),
        RouteStatus::SUCCESS,
        Port::NORTH,
        "XY: R2 to R8 selects NORTH");

    // R8 -> R0: WEST first.
    check_single_route(
        compute_route(8, 0, Port::LOCAL, RoutingMode::XY),
        RouteStatus::SUCCESS,
        Port::WEST,
        "XY: R8 to R0 selects WEST first");

    // R6 -> R0: SOUTH.
    check_single_route(
        compute_route(6, 0, Port::LOCAL, RoutingMode::XY),
        RouteStatus::SUCCESS,
        Port::SOUTH,
        "XY: R6 to R0 selects SOUTH");

    // GROUP 4: WEST-FIRST ROUTING

    // R4 -> R0: WEST must be selected first.
    check_single_route(
        compute_route(4, 0, Port::LOCAL,
                      RoutingMode::WEST_FIRST),
        RouteStatus::SUCCESS,
        Port::WEST,
        "West-First: R4 to R0 selects WEST");

    // R4 -> R8: EAST and NORTH are both minimal.
    RoutingResult adaptive =
        compute_route(4, 8, Port::LOCAL,
                      RoutingMode::WEST_FIRST);

    expect(
        adaptive.status == RouteStatus::SUCCESS &&
        adaptive.candidate_count == 2 &&
        adaptive.contains(Port::EAST) &&
        adaptive.contains(Port::NORTH),
        "West-First: R4 to R8 has EAST and NORTH candidates");

    // R4 -> R2: EAST and SOUTH are both minimal.
    adaptive = compute_route(
        4, 2, Port::LOCAL, RoutingMode::WEST_FIRST);

    expect(
        adaptive.status == RouteStatus::SUCCESS &&
        adaptive.candidate_count == 2 &&
        adaptive.contains(Port::EAST) &&
        adaptive.contains(Port::SOUTH),
        "West-First: R4 to R2 has EAST and SOUTH candidates");

    // NORTH -> WEST is prohibited.
    check_single_route(
        compute_route(4, 0, Port::NORTH,
                      RoutingMode::WEST_FIRST),
        RouteStatus::INVALID_TURN,
        Port::LOCAL,
        "West-First: NORTH-to-WEST turn prohibited");

    // SOUTH -> WEST is prohibited.
    check_single_route(
        compute_route(4, 0, Port::SOUTH,
                      RoutingMode::WEST_FIRST),
        RouteStatus::INVALID_TURN,
        Port::LOCAL,
        "West-First: SOUTH-to-WEST turn prohibited");

    // WEST input -> WEST output is allowed by
    // the specific restrictions in our architecture.
    check_single_route(
        compute_route(4, 0, Port::WEST,
                      RoutingMode::WEST_FIRST),
        RouteStatus::SUCCESS,
        Port::WEST,
        "West-First: WEST input can select WEST output");

    // GROUP 5: LOCAL DESTINATION AND ERROR HANDLING

    RoutingResult local = compute_route(
        4, 4, Port::LOCAL, RoutingMode::WEST_FIRST);

    expect(
        local.status == RouteStatus::LOCAL_DESTINATION &&
        local.candidate_count == 0,
        "Destination reached at current router");

    expect(
        compute_route(0, 9, Port::LOCAL,
                      RoutingMode::WEST_FIRST).status ==
            RouteStatus::INVALID_ROUTER_ID,
        "Invalid destination router rejected");

    expect(
        compute_route(9, 0, Port::LOCAL,
                      RoutingMode::WEST_FIRST).status ==
            RouteStatus::INVALID_ROUTER_ID,
        "Invalid current router rejected");

    expect(
        compute_route(4, 0, static_cast<Port>(255),
                      RoutingMode::WEST_FIRST).status ==
            RouteStatus::INVALID_TURN,
        "Invalid input port rejected");

    // TEST SUMMARY

    std::cout << "\n====================================\n";
    std::cout << "             TEST SUMMARY\n";
    std::cout << "====================================\n";

    std::cout << "Passed : " << passed << '\n';
    std::cout << "Failed : " << failed << '\n';
    std::cout << "Total  : " << passed + failed << '\n';

    if (failed == 0) {
        std::cout << "\nALL ROUTING TESTS PASSED!\n";
    }
    else {
        std::cout << "\nSOME ROUTING TESTS FAILED!\n";
    }

    return (failed == 0) ? 0 : 1;
}

} // namespace case_routing_test

// Original test source: src/systemc_backpressure_smoke.cpp
namespace case_systemc_backpressure_smoke {

using namespace sc_core;
using namespace noc;

int entry(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    constexpr std::size_t NUM_PORTS = 5;
    constexpr std::size_t PACKET_SIZE = 8;

    std::cout << "\n====================================\n";
    std::cout << " SYSTEMC BACKPRESSURE TEST\n";
    std::cout << "====================================\n";

    // 1. Clock and reset

    sc_clock clk("clk", 10, SC_NS);
    sc_signal<bool> reset("reset");

    // 2. Instantiate two routers

    SystemCRouter router0("router_R0", 0, RoutingMode::XY);
    SystemCRouter router1("router_R1", 1, RoutingMode::XY);

    router0.clk(clk);
    router0.reset(reset);

    router1.clk(clk);
    router1.reset(reset);

    // 3. Flit channels

    sc_vector<sc_fifo<Flit>> r0_in_channels(
        "r0_in_channels", NUM_PORTS
    );

    sc_vector<sc_fifo<Flit>> r0_out_channels(
        "r0_out_channels", NUM_PORTS
    );

    sc_vector<sc_fifo<Flit>> r1_in_channels(
        "r1_in_channels", NUM_PORTS
    );

    sc_vector<sc_fifo<Flit>> r1_out_channels(
        "r1_out_channels", NUM_PORTS
    );

    // R1 LOCAL output is deliberately restricted to one flit.
    sc_fifo<Flit> r1_local_output("r1_local_output", 1);

    // 4. Credit channels

    sc_vector<sc_fifo<unsigned>> r0_credit_in(
        "r0_credit_in", NUM_PORTS
    );

    sc_vector<sc_fifo<unsigned>> r0_credit_out(
        "r0_credit_out", NUM_PORTS
    );

    sc_vector<sc_fifo<unsigned>> r1_credit_in(
        "r1_credit_in", NUM_PORTS
    );

    sc_vector<sc_fifo<unsigned>> r1_credit_out(
        "r1_credit_out", NUM_PORTS
    );

    // 5. Bind R0 flit interfaces

    for (std::size_t i = 0; i < NUM_PORTS; ++i) {

        // R0 EAST input receives from R1 WEST output.
        if (i == static_cast<std::size_t>(Port::EAST)) {
            router0.in_flit[i](
                r1_out_channels[static_cast<std::size_t>(Port::WEST)]
            );
        }
        else {
            router0.in_flit[i](r0_in_channels[i]);
        }

        // R0 outputs.
        router0.out_flit[i](r0_out_channels[i]);
    }

    // 6. Bind R1 flit interfaces

    for (std::size_t i = 0; i < NUM_PORTS; ++i) {

        // R1 WEST input receives from R0 EAST output.
        if (i == static_cast<std::size_t>(Port::WEST)) {
            router1.in_flit[i](
                r0_out_channels[static_cast<std::size_t>(Port::EAST)]
            );
        }
        else {
            router1.in_flit[i](r1_in_channels[i]);
        }

        // R1 LOCAL output has capacity one.
        if (i == static_cast<std::size_t>(Port::LOCAL)) {
            router1.out_flit[i](r1_local_output);
        }
        else {
            router1.out_flit[i](r1_out_channels[i]);
        }
    }

    // 7. Bind R0 credit interfaces

    for (std::size_t i = 0; i < NUM_PORTS; ++i) {

        router0.credit_in[i](r0_credit_in[i]);

        // R0 EAST returns credits to R1 WEST.
        if (i == static_cast<std::size_t>(Port::EAST)) {
            router0.credit_out[i](
                r1_credit_in[static_cast<std::size_t>(Port::WEST)]
            );
        }
        else {
            router0.credit_out[i](r0_credit_out[i]);
        }
    }

    // 8. Bind R1 credit interfaces

    for (std::size_t i = 0; i < NUM_PORTS; ++i) {

        router1.credit_in[i](r1_credit_in[i]);

        // R1 WEST returns credits to R0 EAST.
        if (i == static_cast<std::size_t>(Port::WEST)) {
            router1.credit_out[i](
                r0_credit_in[static_cast<std::size_t>(Port::EAST)]
            );
        }
        else {
            router1.credit_out[i](r1_credit_out[i]);
        }
    }

    // 9. Reset

    reset.write(true);
    sc_start(20, SC_NS);
    reset.write(false);

    std::cout << "\n[PASS] R0 and R1 initialized.\n";

    // 10. Create an eight-flit packet

    const std::array<Flit, PACKET_SIZE> packet = {

        make_flit(FlitType::HEAD, 20, 0, 1, 0,
                  QoS::NORMAL, 0x1001),

        make_flit(FlitType::BODY, 20, 0, 1, 1,
                  QoS::NORMAL, 0x1002),

        make_flit(FlitType::BODY, 20, 0, 1, 2,
                  QoS::NORMAL, 0x1003),

        make_flit(FlitType::BODY, 20, 0, 1, 3,
                  QoS::NORMAL, 0x1004),

        make_flit(FlitType::BODY, 20, 0, 1, 4,
                  QoS::NORMAL, 0x1005),

        make_flit(FlitType::BODY, 20, 0, 1, 5,
                  QoS::NORMAL, 0x1006),

        make_flit(FlitType::BODY, 20, 0, 1, 6,
                  QoS::NORMAL, 0x1007),

        make_flit(FlitType::TAIL, 20, 0, 1, 7,
                  QoS::NORMAL, 0x1008)
    };

    // 11. Inject packet into R0 LOCAL input

    std::cout << "\nInjecting eight-flit packet into R0...\n";

    for (const Flit& flit : packet) {

        if (!r0_in_channels[
                static_cast<std::size_t>(Port::LOCAL)
            ].nb_write(flit)) {

            std::cerr << "[FAIL] Packet injection failed.\n";
            return 1;
        }
    }

    std::cout << "[PASS] Eight flits injected.\n";

    // 12. Allow congestion to develop

    std::cout << "\nRestricting R1 LOCAL output capacity to 1...\n";

    sc_start(300, SC_NS);

    const std::size_t buffered_flits =
        r1_local_output.num_available();

    const std::size_t remaining_credits =
        router0.get_available_credits(Port::EAST);

    std::cout << "\n--- Congestion Status ---\n";

    std::cout << "R1 LOCAL buffered flits: "
              << buffered_flits << "/1\n";

    std::cout << "R0 EAST available credits: "
              << remaining_credits << "/4\n";

    if (buffered_flits != 1) {
        std::cerr << "[FAIL] R1 LOCAL output did not become full.\n";
        return 1;
    }

    std::cout << "[PASS] R1 LOCAL output buffer is full.\n";

    if (remaining_credits == 0) {
        std::cout << "[PASS] R0 EAST credits exhausted under congestion.\n";
    }
    else {
        std::cout << "[INFO] R0 EAST still has "
                  << remaining_credits
                  << " credits.\n";
    }

    // 13. Drain output and return PE credits

    std::cout << "\nDraining R1 LOCAL output...\n";

    std::size_t received_count = 0;
    std::size_t simulation_cycles = 0;

    Flit received{};

    while (received_count < PACKET_SIZE &&
           simulation_cycles < 100) {

        // Consume all currently available output flits.
        while (r1_local_output.nb_read(received)) {

            if (received_count >= PACKET_SIZE) {
                std::cerr << "[FAIL] Unexpected extra flit.\n";
                return 1;
            }

            // Check data integrity and packet ordering.
            if (received.lower != packet[received_count].lower ||
                received.upper != packet[received_count].upper) {

                std::cerr << "[FAIL] Flit mismatch at index "
                          << received_count << ".\n";

                return 1;
            }

            ++received_count;

            // Return one LOCAL output credit to R1
            // after the PE consumes one flit.
            if (!r1_credit_in[
                    static_cast<std::size_t>(Port::LOCAL)
                ].nb_write(1u)) {

                std::cerr << "[FAIL] Could not return LOCAL credit.\n";
                return 1;
            }
        }

        // Advance one clock period.
        sc_start(10, SC_NS);
        ++simulation_cycles;
    }

    // 14. Final output draining and credit return

    while (r1_local_output.nb_read(received)) {

        if (received_count >= PACKET_SIZE) {
            std::cerr << "[FAIL] Unexpected extra flit.\n";
            return 1;
        }

        if (received.lower != packet[received_count].lower ||
            received.upper != packet[received_count].upper) {

            std::cerr << "[FAIL] Final flit mismatch.\n";
            return 1;
        }

        ++received_count;

        // Return one LOCAL credit for this consumed flit.
        if (!r1_credit_in[
                static_cast<std::size_t>(Port::LOCAL)
            ].nb_write(1u)) {

            std::cerr << "[FAIL] Could not return final LOCAL credit.\n";
            return 1;
        }
    }

    // 15. Verify packet delivery

    std::cout << "\n--- Packet Delivery ---\n";

    std::cout << "Expected flits: "
              << PACKET_SIZE << "\n";

    std::cout << "Received flits: "
              << received_count << "\n";

    if (received_count != PACKET_SIZE) {
        std::cerr << "[FAIL] Packet was not completely delivered.\n";
        return 1;
    }

    std::cout << "[PASS] All eight flits received at R1 LOCAL.\n";
    std::cout << "[PASS] Packet order and data integrity preserved.\n";

    // 16. Allow credit-return pipelines to settle

    sc_start(50, SC_NS);

    const std::size_t final_credits =
        router0.get_available_credits(Port::EAST);

    std::cout << "\n--- Final Credit Status ---\n";

    std::cout << "R0 EAST available credits: "
              << final_credits << "/4\n";

    if (final_credits != RouterCore::FIFO_DEPTH) {
        std::cerr << "[FAIL] Credits were not fully restored.\n";
        return 1;
    }

    std::cout << "[PASS] All four EAST credits restored.\n";

    // 17. Check protocol errors

    if (router0.get_protocol_error_count() != 0 ||
        router1.get_protocol_error_count() != 0) {

        std::cerr << "[FAIL] Router protocol errors detected.\n";
        return 1;
    }

    std::cout << "[PASS] R0 protocol errors: 0\n";
    std::cout << "[PASS] R1 protocol errors: 0\n";

    // 18. Final result

    std::cout << "\n====================================\n";
    std::cout << " BACKPRESSURE TEST: PASS\n";
    std::cout << "====================================\n";

    return 0;
}

} // namespace case_systemc_backpressure_smoke

// Original test source: src/systemc_fifo_smoke.cpp
namespace case_systemc_fifo_smoke {

using namespace sc_core;
using namespace std;

SC_MODULE(FlitConsumer)
{
    sc_fifo_in<noc::Flit> input;

    SC_CTOR(FlitConsumer)
    {
        SC_THREAD(run);
    }

    void run()
    {
        wait(1, SC_NS);

        noc::Flit received;

        if (input.nb_read(received))
        {
            cout << "[PASS] SystemC FIFO transferred custom Flit." << endl;
            cout << "Lower 64 bits : " << received.lower << endl;
            cout << "Upper 8 bits  : " << static_cast<unsigned>(received.upper) << endl;
        }
        else
        {
            cout << "[FAIL] Could not read Flit from SystemC FIFO." << endl;
        }

        sc_stop();
    }
};

int entry(int argc, char* argv[])
{
    sc_fifo<noc::Flit> channel("channel", 4);

    noc::Flit transmitted;
    transmitted.lower = 0x123456789ABCDEF0ULL;
    transmitted.upper = 0xAB;

    if (!channel.nb_write(transmitted))
    {
        cout << "[FAIL] Could not write Flit to SystemC FIFO." << endl;
        return 1;
    }

    FlitConsumer consumer("consumer");
    consumer.input(channel);

    cout << "Starting SystemC FIFO test..." << endl;
    sc_start();

    return 0;
}
} // namespace case_systemc_fifo_smoke

// Original test source: src/systemc_mesh_smoke.cpp
namespace case_systemc_mesh_smoke {

using namespace sc_core;
using namespace noc;

int entry(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    constexpr std::size_t NUM_ROUTERS = 9;
    constexpr std::size_t PACKET_SIZE = 4;

    std::cout << "\n====================================\n";
    std::cout << " 3x3 MESH SYSTEMC SMOKE TEST\n";
    std::cout << "====================================\n";

    // 1. Clock and reset

    sc_clock clk("clk", 10, SC_NS);
    sc_signal<bool> reset("reset");

    // 2. Instantiate complete 3x3 mesh

    SystemCMesh mesh("mesh", RoutingMode::XY);

    mesh.clk(clk);
    mesh.reset(reset);

    // 3. Create PE channels for all nine routers

    sc_vector<sc_fifo<Flit>> pe_tx_channels(
        "pe_tx_channels", NUM_ROUTERS
    );

    sc_vector<sc_fifo<Flit>> pe_rx_channels(
        "pe_rx_channels", NUM_ROUTERS
    );

    sc_vector<sc_fifo<unsigned>> pe_credit_return_channels(
        "pe_credit_return_channels", NUM_ROUTERS
    );

    sc_vector<sc_fifo<unsigned>> pe_credit_out_channels(
        "pe_credit_out_channels", NUM_ROUTERS
    );

    for (std::size_t i = 0; i < NUM_ROUTERS; ++i) {

        mesh.pe_tx[i](pe_tx_channels[i]);
        mesh.pe_rx[i](pe_rx_channels[i]);

        mesh.pe_credit_return[i](
            pe_credit_return_channels[i]
        );

        mesh.pe_credit_out[i](
            pe_credit_out_channels[i]
        );
    }

    // 4. Apply reset

    reset.write(true);
    sc_start(20, SC_NS);
    reset.write(false);

    std::cout << "\n[PASS] All nine routers initialized.\n";

    // 5. Define packet from R0 to R8

    // Router coordinates:
    // R0 = (0,0)
    // R8 = (2,2)
    //
    // Expected XY path:
    // R0 -> R1 -> R2 -> R5 -> R8
    //
    // EAST, EAST, NORTH, NORTH.

    const std::array<Flit, PACKET_SIZE> packet = {

        make_flit(
            FlitType::HEAD, 40, 0, 8, 0,
            QoS::NORMAL, 0x4001
        ),

        make_flit(
            FlitType::BODY, 40, 0, 8, 1,
            QoS::NORMAL, 0x4002
        ),

        make_flit(
            FlitType::BODY, 40, 0, 8, 2,
            QoS::NORMAL, 0x4003
        ),

        make_flit(
            FlitType::TAIL, 40, 0, 8, 3,
            QoS::NORMAL, 0x4004
        )
    };

    // 6. Inject packet into R0 LOCAL

    std::cout << "\nInjecting packet at R0...\n";

    for (const Flit& flit : packet) {

        if (!pe_tx_channels[0].nb_write(flit)) {
            std::cerr << "[FAIL] R0 packet injection failed.\n";
            return 1;
        }
    }

    std::cout << "[PASS] Four flits injected into R0.\n";

    // 7. Run mesh simulation

    std::cout << "\nRunning 3x3 mesh simulation...\n";

    sc_start(500, SC_NS);

    // 8. Read destination R8 LOCAL output

    std::cout << "\nChecking R8 LOCAL output...\n";

    std::size_t received_count = 0;
    Flit received{};

    while (pe_rx_channels[8].nb_read(received)) {

        if (received_count >= PACKET_SIZE) {
            std::cerr << "[FAIL] Unexpected extra flit at R8.\n";
            return 1;
        }

        // Verify complete 72-bit flit contents.
        if (received.lower != packet[received_count].lower ||
            received.upper != packet[received_count].upper) {

            std::cerr << "[FAIL] Flit mismatch at index "
                      << received_count << ".\n";

            return 1;
        }

        ++received_count;

        // Return one credit to R8 LOCAL after PE consumption.
        if (!pe_credit_return_channels[8].nb_write(1u)) {
            std::cerr << "[FAIL] Could not return R8 LOCAL credit.\n";
            return 1;
        }
    }

    // 9. Verify packet delivery

    std::cout << "\n--- Packet Delivery ---\n";

    std::cout << "Expected flits: "
              << PACKET_SIZE << "\n";

    std::cout << "Received flits: "
              << received_count << "\n";

    if (received_count != PACKET_SIZE) {
        std::cerr << "[FAIL] Packet was not completely delivered.\n";
        return 1;
    }

    std::cout << "[PASS] All four flits received at R8.\n";
    std::cout << "[PASS] Packet contents preserved.\n";

    // 10. Allow credit pipelines to settle

    sc_start(100, SC_NS);

    std::cout << "\n--- Link Credit Verification ---\n";

    // Expected route:
    // R0 EAST -> R1 WEST
    // R1 EAST -> R2 WEST
    // R2 NORTH -> R5 SOUTH
    // R5 NORTH -> R8 SOUTH

    const std::array<std::size_t, 4> route_routers = {
        0, 1, 2, 5
    };

    const std::array<Port, 4> route_ports = {
        Port::EAST,
        Port::EAST,
        Port::NORTH,
        Port::NORTH
    };

    for (std::size_t i = 0; i < route_routers.size(); ++i) {

        const std::size_t credits =
            mesh.get_available_credits(
                route_routers[i],
                route_ports[i]
            );

        std::cout << "R" << route_routers[i]
                  << " output port "
                  << static_cast<unsigned>(route_ports[i])
                  << " credits: "
                  << credits << "/4\n";

        if (credits != RouterCore::FIFO_DEPTH) {
            std::cerr << "[FAIL] Credits not restored at R"
                      << route_routers[i] << ".\n";
            return 1;
        }
    }

    std::cout << "[PASS] All four route links restored their credits.\n";

    // 11. Check all router protocol errors

    std::cout << "\n--- Router Protocol Error Check ---\n";

    for (std::size_t i = 0; i < NUM_ROUTERS; ++i) {

        const std::size_t errors =
            mesh.get_protocol_error_count(i);

        std::cout << "R" << i
                  << " protocol errors: "
                  << errors << "\n";

        if (errors != 0) {
            std::cerr << "[FAIL] Protocol error at R"
                      << i << ".\n";
            return 1;
        }
    }

    // 12. Final result

    std::cout << "\n====================================\n";
    std::cout << " 3x3 MESH SYSTEMC TEST: PASS\n";
    std::cout << "====================================\n";

    return 0;
}

} // namespace case_systemc_mesh_smoke

// Original test source: src/systemc_mesh_waveform_demo.cpp
namespace case_systemc_mesh_waveform_demo {

using namespace sc_core;

namespace {

class MeshWaveformBench : public sc_module {
    SC_HAS_PROCESS(MeshWaveformBench);

public:
    sc_in<bool> clk{"clk"};
    sc_in<bool> reset{"reset"};

    // End-to-end packet-transfer observability.
    sc_signal<unsigned> cycle{"cycle"};
    sc_signal<unsigned> pe6_transmitted_flits{"pe6_transmitted_flits"};
    sc_signal<unsigned> pe4_received_flits{"pe4_received_flits"};
    sc_signal<unsigned> committed_head_decisions{"committed_head_decisions"};
    sc_signal<unsigned> r6_selected_output{"r6_selected_output"};
    sc_signal<unsigned> r7_selected_output{"r7_selected_output"};
    sc_signal<unsigned> r4_selected_output{"r4_selected_output"};

    // Credit and buffer observability along the expected R6 -> R7 -> R4 path.
    sc_signal<unsigned> r6_east_credits{"r6_east_credits"};
    sc_signal<unsigned> r6_south_credits{"r6_south_credits"};
    sc_signal<unsigned> r6_local_fifo_occupancy{"r6_local_fifo_occupancy"};
    sc_signal<unsigned> r7_west_fifo_occupancy{"r7_west_fifo_occupancy"};
    sc_signal<unsigned> r7_south_credits{"r7_south_credits"};
    sc_signal<unsigned> r4_north_fifo_occupancy{"r4_north_fifo_occupancy"};

private:
    static constexpr unsigned SOURCE = 6;
    static constexpr unsigned DESTINATION = 4;
    static constexpr unsigned PACKET_ID = 0x42;
    static constexpr unsigned PACKET_FLITS = 4;

    SystemCNoC noc_system;
    sc_vector<sc_fifo<noc::Flit>> traffic_channels;
    sc_vector<sc_fifo<noc::Flit>> receive_channels;
    unsigned cycle_count = 0;
    unsigned received_count = 0;

    static unsigned last_output_for_packet(
        const SystemCNoC& system,
        int router_id)
    {
        const auto& trace = system.get_router_routing_trace(router_id);
        for (auto it = trace.rbegin(); it != trace.rend(); ++it) {
            if (it->packet_id == PACKET_ID) {
                return static_cast<unsigned>(it->output_port);
            }
        }
        return 0;
    }

    unsigned count_target_decisions() const
    {
        unsigned total = 0;
        for (int router = 0; router < 9; ++router) {
            const auto& trace = noc_system.get_router_routing_trace(router);
            for (const auto& entry : trace) {
                if (entry.packet_id == PACKET_ID) ++total;
            }
        }
        return total;
    }

    void sample()
    {
        cycle.write(cycle_count);
        pe6_transmitted_flits.write(
            noc_system.get_pe_transmitted_flits(SOURCE));
        pe4_received_flits.write(received_count);
        committed_head_decisions.write(count_target_decisions());

        r6_selected_output.write(last_output_for_packet(noc_system, 6));
        r7_selected_output.write(last_output_for_packet(noc_system, 7));
        r4_selected_output.write(last_output_for_packet(noc_system, 4));

        r6_east_credits.write(
            noc_system.get_router_credits(6, noc::Port::EAST));
        r6_south_credits.write(
            noc_system.get_router_credits(6, noc::Port::SOUTH));
        r6_local_fifo_occupancy.write(static_cast<unsigned>(
            noc_system.get_router_fifo_occupancy(6, noc::Port::LOCAL)));
        r7_west_fifo_occupancy.write(static_cast<unsigned>(
            noc_system.get_router_fifo_occupancy(7, noc::Port::WEST)));
        r7_south_credits.write(
            noc_system.get_router_credits(7, noc::Port::SOUTH));
        r4_north_fifo_occupancy.write(static_cast<unsigned>(
            noc_system.get_router_fifo_occupancy(4, noc::Port::NORTH)));
    }

    void run()
    {
        wait(reset.negedge_event());

        // Inject one four-flit packet from R6 to R4.
        for (unsigned seq = 0; seq < PACKET_FLITS; ++seq) {
            noc::FlitType type = noc::FlitType::BODY;
            if (seq == 0) type = noc::FlitType::HEAD;
            if (seq == PACKET_FLITS - 1) type = noc::FlitType::TAIL;

            traffic_channels[SOURCE].write(noc::make_flit(
                type,
                PACKET_ID,
                SOURCE,
                DESTINATION,
                static_cast<uint8_t>(seq),
                noc::QoS::NORMAL,
                0xA5000000u | seq));
        }

        // Observe at the falling edge, after the positive-edge router/PE methods.
        for (unsigned i = 0; i < 160; ++i) {
            wait(clk.negedge_event());
            ++cycle_count;

            noc::Flit received{};
            while (receive_channels[DESTINATION].nb_read(received)) {
                if (noc::get_packet_id(received) == PACKET_ID) {
                    ++received_count;
                }
            }
            sample();
        }
    }

public:
    explicit MeshWaveformBench(sc_module_name name)
        : sc_module(name),
          noc_system("noc_system", noc::RoutingMode::XY),
          traffic_channels("traffic_channels"),
          receive_channels("receive_channels")
    {
        traffic_channels.init(9, [](const char* n, std::size_t) {
            return new sc_fifo<noc::Flit>(n, 16);
        });
        receive_channels.init(9, [](const char* n, std::size_t) {
            return new sc_fifo<noc::Flit>(n, 16);
        });

        noc_system.clk(clk);
        noc_system.reset(reset);
        for (int pe = 0; pe < 9; ++pe) {
            noc_system.traffic_in[pe](traffic_channels[pe]);
            noc_system.received_out[pe](receive_channels[pe]);
        }

        SC_THREAD(run);
    }

    unsigned received_flits() const { return received_count; }
};

} // namespace

int entry(int, char**)
{
    // No explicit time-unit setter is required: all simulation times below use sc_time(..., SC_NS).

    sc_clock clk("clk", sc_time(10, SC_NS));
    sc_signal<bool> reset("reset");
    MeshWaveformBench bench("mesh_waveform_bench");
    bench.clk(clk);
    bench.reset(reset);

    sc_trace_file* packet_vcd = sc_create_vcd_trace_file(
        "results/waveforms/mesh_packet_transmission");
    sc_trace_file* credit_vcd = sc_create_vcd_trace_file(
        "results/waveforms/mesh_credit_flow_control");

    if (!packet_vcd || !credit_vcd) {
        std::cerr << "[FAIL] Could not create mesh VCD files.\n";
        if (packet_vcd) sc_close_vcd_trace_file(packet_vcd);
        if (credit_vcd) sc_close_vcd_trace_file(credit_vcd);
        return 1;
    }

    sc_trace(packet_vcd, clk, "clk");
    sc_trace(packet_vcd, reset, "reset");
    sc_trace(packet_vcd, bench.cycle, "cycle");
    sc_trace(packet_vcd, bench.pe6_transmitted_flits, "pe6_transmitted_flits");
    sc_trace(packet_vcd, bench.pe4_received_flits, "pe4_received_flits");
    sc_trace(packet_vcd, bench.committed_head_decisions, "committed_head_decisions");
    sc_trace(packet_vcd, bench.r6_selected_output, "r6_selected_output");
    sc_trace(packet_vcd, bench.r7_selected_output, "r7_selected_output");
    sc_trace(packet_vcd, bench.r4_selected_output, "r4_selected_output");

    sc_trace(credit_vcd, clk, "clk");
    sc_trace(credit_vcd, reset, "reset");
    sc_trace(credit_vcd, bench.cycle, "cycle");
    sc_trace(credit_vcd, bench.r6_east_credits, "r6_east_credits");
    sc_trace(credit_vcd, bench.r6_south_credits, "r6_south_credits");
    sc_trace(credit_vcd, bench.r6_local_fifo_occupancy, "r6_local_fifo_occupancy");
    sc_trace(credit_vcd, bench.r7_west_fifo_occupancy, "r7_west_fifo_occupancy");
    sc_trace(credit_vcd, bench.r7_south_credits, "r7_south_credits");
    sc_trace(credit_vcd, bench.r4_north_fifo_occupancy, "r4_north_fifo_occupancy");

    reset.write(true);
    sc_start(sc_time(20, SC_NS));
    reset.write(false);
    sc_start(sc_time(1700, SC_NS));

    sc_close_vcd_trace_file(packet_vcd);
    sc_close_vcd_trace_file(credit_vcd);

    std::cout << "Received target flits: " << bench.received_flits() << "/4\n";
    if (bench.received_flits() != 4) {
        std::cerr << "[FAIL] Mesh waveform packet did not fully arrive.\n";
        return 1;
    }

    std::cout << "[PASS] 3x3 mesh packet waveform completed.\n";
    std::cout << "[PASS] Mesh VCD files written to results/waveforms/.\n";
    return 0;
}

} // namespace case_systemc_mesh_waveform_demo

// Original test source: src/systemc_multi_packet_smoke.cpp
namespace case_systemc_multi_packet_smoke {

using namespace sc_core;
using namespace noc;

int entry(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    constexpr std::size_t NUM_PORTS = 5;
    constexpr std::size_t TOTAL_FLITS = 16;

    std::cout << "\n====================================\n";
    std::cout << " SYSTEMC MULTI-PACKET TEST\n";
    std::cout << "====================================\n";

    // 1. Clock and reset

    sc_clock clk("clk", 10, SC_NS);
    sc_signal<bool> reset("reset");

    // 2. Instantiate routers

    SystemCRouter router0("router_R0", 0, RoutingMode::XY);
    SystemCRouter router1("router_R1", 1, RoutingMode::XY);

    router0.clk(clk);
    router0.reset(reset);

    router1.clk(clk);
    router1.reset(reset);

    // 3. Flit channels

    sc_vector<sc_fifo<Flit>> r0_in_channels(
        "r0_in_channels", NUM_PORTS
    );

    sc_vector<sc_fifo<Flit>> r0_out_channels(
        "r0_out_channels", NUM_PORTS
    );

    sc_vector<sc_fifo<Flit>> r1_in_channels(
        "r1_in_channels", NUM_PORTS
    );

    sc_vector<sc_fifo<Flit>> r1_out_channels(
        "r1_out_channels", NUM_PORTS
    );

    // Source injection channel: capacity 32.
    sc_fifo<Flit> source_local("source_local", 32);

    // R1 LOCAL output: capacity restricted to one flit.
    sc_fifo<Flit> r1_local_output("r1_local_output", 1);

    // 4. Credit channels

    sc_vector<sc_fifo<unsigned>> r0_credit_in(
        "r0_credit_in", NUM_PORTS
    );

    sc_vector<sc_fifo<unsigned>> r0_credit_out(
        "r0_credit_out", NUM_PORTS
    );

    sc_vector<sc_fifo<unsigned>> r1_credit_in(
        "r1_credit_in", NUM_PORTS
    );

    sc_vector<sc_fifo<unsigned>> r1_credit_out(
        "r1_credit_out", NUM_PORTS
    );

    // 5. Bind R0 flit interfaces

    for (std::size_t i = 0; i < NUM_PORTS; ++i) {

        // R0 LOCAL receives injected traffic.
        if (i == static_cast<std::size_t>(Port::LOCAL)) {
            router0.in_flit[i](source_local);
        }
        // R0 EAST receives from R1 WEST.
        else if (i == static_cast<std::size_t>(Port::EAST)) {
            router0.in_flit[i](
                r1_out_channels[static_cast<std::size_t>(Port::WEST)]
            );
        }
        else {
            router0.in_flit[i](r0_in_channels[i]);
        }

        // R0 EAST transmits to R1 WEST.
        router0.out_flit[i](r0_out_channels[i]);
    }

    // 6. Bind R1 flit interfaces

    for (std::size_t i = 0; i < NUM_PORTS; ++i) {

        // R1 WEST receives from R0 EAST.
        if (i == static_cast<std::size_t>(Port::WEST)) {
            router1.in_flit[i](
                r0_out_channels[static_cast<std::size_t>(Port::EAST)]
            );
        }
        else {
            router1.in_flit[i](r1_in_channels[i]);
        }

        // R1 LOCAL output is restricted to one flit.
        if (i == static_cast<std::size_t>(Port::LOCAL)) {
            router1.out_flit[i](r1_local_output);
        }
        else {
            router1.out_flit[i](r1_out_channels[i]);
        }
    }

    // 7. Bind R0 credit interfaces

    for (std::size_t i = 0; i < NUM_PORTS; ++i) {

        router0.credit_in[i](r0_credit_in[i]);

        // R0 EAST returns credits to R1 WEST.
        if (i == static_cast<std::size_t>(Port::EAST)) {
            router0.credit_out[i](
                r1_credit_in[static_cast<std::size_t>(Port::WEST)]
            );
        }
        else {
            router0.credit_out[i](r0_credit_out[i]);
        }
    }

    // 8. Bind R1 credit interfaces

    for (std::size_t i = 0; i < NUM_PORTS; ++i) {

        router1.credit_in[i](r1_credit_in[i]);

        // R1 WEST returns credits to R0 EAST.
        if (i == static_cast<std::size_t>(Port::WEST)) {
            router1.credit_out[i](
                r0_credit_in[static_cast<std::size_t>(Port::EAST)]
            );
        }
        else {
            router1.credit_out[i](r1_credit_out[i]);
        }
    }

    // 9. Apply reset

    reset.write(true);
    sc_start(20, SC_NS);
    reset.write(false);

    std::cout << "\n[PASS] R0 and R1 initialized.\n";

    // 10. Generate three consecutive packets

    std::vector<Flit> expected_packet;
    expected_packet.reserve(TOTAL_FLITS);

    auto append_packet =
        [&expected_packet](
            std::uint16_t packet_id,
            std::uint8_t length,
            std::uint32_t payload_base
        ) {

            for (std::uint8_t seq = 0; seq < length; ++seq) {

                FlitType type;

                if (seq == 0) {
                    type = FlitType::HEAD;
                }
                else if (seq == length - 1) {
                    type = FlitType::TAIL;
                }
                else {
                    type = FlitType::BODY;
                }

                expected_packet.push_back(
                    make_flit(
                        type,
                        packet_id,
                        0,                  // Source R0
                        1,                  // Destination R1
                        seq,
                        QoS::NORMAL,
                        payload_base + seq
                    )
                );
            }
        };

    append_packet(30, 4, 0x3000);
    append_packet(31, 8, 0x3100);
    append_packet(32, 4, 0x3200);

    if (expected_packet.size() != TOTAL_FLITS) {
        std::cerr << "[FAIL] Expected packet generation error.\n";
        return 1;
    }

    std::cout << "\n--- Traffic Configuration ---\n";
    std::cout << "Packet 30: 4 flits\n";
    std::cout << "Packet 31: 8 flits\n";
    std::cout << "Packet 32: 4 flits\n";
    std::cout << "Total: 16 flits\n";

    // 11. Inject all three packets into R0

    std::cout << "\nInjecting packets into R0 LOCAL...\n";

    for (const Flit& flit : expected_packet) {

        if (!source_local.nb_write(flit)) {
            std::cerr << "[FAIL] Packet injection failed.\n";
            return 1;
        }
    }

    std::cout << "[PASS] All 16 flits injected.\n";

    // 12. Allow congestion to develop

    std::cout << "\nCreating congestion at R1 LOCAL...\n";

    sc_start(300, SC_NS);

    const std::size_t buffered_flits =
        r1_local_output.num_available();

    const std::size_t initial_credits =
        router0.get_available_credits(Port::EAST);

    std::cout << "\n--- Congestion Status ---\n";

    std::cout << "R1 LOCAL occupancy: "
              << buffered_flits << "/1\n";

    std::cout << "R0 EAST credits: "
              << initial_credits << "/4\n";

    if (buffered_flits != 1) {
        std::cerr << "[FAIL] R1 LOCAL output did not become full.\n";
        return 1;
    }

    std::cout << "[PASS] R1 LOCAL output is full.\n";

    if (initial_credits != 0) {
        std::cerr << "[FAIL] Expected R0 EAST credits to be exhausted.\n";
        return 1;
    }

    std::cout << "[PASS] R0 EAST credits exhausted.\n";

    // 13. Drain output and return PE credits

    std::cout << "\nDraining R1 LOCAL output...\n";

    std::vector<Flit> received_packet;
    received_packet.reserve(TOTAL_FLITS);

    std::size_t simulation_cycles = 0;
    constexpr std::size_t MAX_DRAIN_CYCLES = 500;

    Flit received{};

    while (received_packet.size() < TOTAL_FLITS &&
           simulation_cycles < MAX_DRAIN_CYCLES) {

        // Consume all currently available output flits.
        while (r1_local_output.nb_read(received)) {

            if (received_packet.size() >= TOTAL_FLITS) {
                std::cerr << "[FAIL] Unexpected extra flit.\n";
                return 1;
            }

            received_packet.push_back(received);

            // Return one credit to R1 LOCAL after PE consumption.
            if (!r1_credit_in[
                    static_cast<std::size_t>(Port::LOCAL)
                ].nb_write(1u)) {

                std::cerr << "[FAIL] Could not return LOCAL credit.\n";
                return 1;
            }
        }

        // Advance one clock period.
        sc_start(10, SC_NS);
        ++simulation_cycles;
    }

    // 14. Final output drain

    while (r1_local_output.nb_read(received)) {

        received_packet.push_back(received);

        if (!r1_credit_in[
                static_cast<std::size_t>(Port::LOCAL)
            ].nb_write(1u)) {

            std::cerr << "[FAIL] Could not return final LOCAL credit.\n";
            return 1;
        }
    }

    // 15. Verify total packet delivery

    std::cout << "\n--- Packet Delivery ---\n";

    std::cout << "Expected flits: "
              << expected_packet.size() << "\n";

    std::cout << "Received flits: "
              << received_packet.size() << "\n";

    if (received_packet.size() != expected_packet.size()) {
        std::cerr << "[FAIL] Packet delivery incomplete.\n";
        return 1;
    }

    std::cout << "[PASS] All 16 flits received.\n";

    // 16. Verify complete flit integrity and ordering

    for (std::size_t i = 0; i < expected_packet.size(); ++i) {

        if (received_packet[i].lower != expected_packet[i].lower ||
            received_packet[i].upper != expected_packet[i].upper) {

            std::cerr << "[FAIL] Flit mismatch at index "
                      << i << ".\n";

            return 1;
        }
    }

    std::cout << "[PASS] All flit contents preserved.\n";
    std::cout << "[PASS] No flit loss, duplication, or reordering.\n";

    // 17. Verify individual packet delivery

    std::size_t packet30_count = 0;
    std::size_t packet31_count = 0;
    std::size_t packet32_count = 0;

    for (const Flit& flit : received_packet) {

        const std::uint16_t packet_id = get_packet_id(flit);

        if (packet_id == 30) {
            ++packet30_count;
        }
        else if (packet_id == 31) {
            ++packet31_count;
        }
        else if (packet_id == 32) {
            ++packet32_count;
        }
        else {
            std::cerr << "[FAIL] Unexpected packet ID: "
                      << packet_id << "\n";
            return 1;
        }
    }

    std::cout << "\n--- Individual Packet Results ---\n";

    std::cout << "Packet 30: "
              << packet30_count << "/4 flits\n";

    std::cout << "Packet 31: "
              << packet31_count << "/8 flits\n";

    std::cout << "Packet 32: "
              << packet32_count << "/4 flits\n";

    if (packet30_count != 4 ||
        packet31_count != 8 ||
        packet32_count != 4) {

        std::cerr << "[FAIL] Individual packet verification failed.\n";
        return 1;
    }

    std::cout << "[PASS] All three packets delivered completely.\n";

    // 18. Allow credit pipelines to settle

    sc_start(100, SC_NS);

    const std::size_t r0_east_credits =
        router0.get_available_credits(Port::EAST);

    const std::size_t r1_local_credits =
        router1.get_available_credits(Port::LOCAL);

    std::cout << "\n--- Final Credit Status ---\n";

    std::cout << "R0 EAST credits: "
              << r0_east_credits << "/4\n";

    std::cout << "R1 LOCAL credits: "
              << r1_local_credits << "/4\n";

    if (r0_east_credits != RouterCore::FIFO_DEPTH) {
        std::cerr << "[FAIL] R0 EAST credits not restored.\n";
        return 1;
    }

    if (r1_local_credits != RouterCore::FIFO_DEPTH) {
        std::cerr << "[FAIL] R1 LOCAL credits not restored.\n";
        return 1;
    }

    std::cout << "[PASS] All credits restored.\n";

    // 19. Protocol error checks

    if (router0.get_protocol_error_count() != 0 ||
        router1.get_protocol_error_count() != 0) {

        std::cerr << "[FAIL] Router protocol errors detected.\n";
        return 1;
    }

    std::cout << "[PASS] R0 protocol errors: 0\n";
    std::cout << "[PASS] R1 protocol errors: 0\n";

    // 20. Final result

    std::cout << "\n====================================\n";
    std::cout << " MULTI-PACKET SYSTEMC TEST: PASS\n";
    std::cout << "====================================\n";

    return 0;
}

} // namespace case_systemc_multi_packet_smoke

// Original test source: src/systemc_noc_smoke.cpp
namespace case_systemc_noc_smoke {

using namespace sc_core;
using namespace noc;

int entry(int argc, char* argv[])
{
    std::cout << "\n====================================\n";
    std::cout << " 3x3 SYSTEMC NOC INTEGRATION TEST\n";
    std::cout << "====================================\n\n";

    // Clock and reset
    sc_clock clk("clk", 10, SC_NS);
    sc_signal<bool> reset("reset");

    // Top-level NoC using XY routing
    SystemCNoC noc_system("noc_system", RoutingMode::XY);

    noc_system.clk(clk);
    noc_system.reset(reset);

    // External traffic and receive channels for nine PEs
    sc_vector<sc_fifo<Flit>> traffic_channels("traffic_channels", 9);
    sc_vector<sc_fifo<Flit>> receive_channels("receive_channels", 9);

    for (int i = 0; i < 9; i++)
    {
        noc_system.traffic_in[i](traffic_channels[i]);
        noc_system.received_out[i](receive_channels[i]);
    }

    // Apply reset
    reset.write(true);
    sc_start(20, SC_NS);

    reset.write(false);
    sc_start(10, SC_NS);

    bool all_passed = true;

    std::cout << "[PASS] Top-level NoC initialized.\n";
    std::cout << "[PASS] Nine Processing Elements connected.\n";
    std::cout << "[PASS] Nine routers connected.\n";

    // Create a four-flit packet from PE0 to PE8
    constexpr unsigned PACKET_ID = 40;
    constexpr unsigned SOURCE = 0;
    constexpr unsigned DESTINATION = 8;
    constexpr unsigned PACKET_LENGTH = 4;

    std::array<Flit, PACKET_LENGTH> packet =
    {
        make_flit(FlitType::HEAD, PACKET_ID, SOURCE,
                  DESTINATION, 0, QoS::NORMAL, 0x4001),

        make_flit(FlitType::BODY, PACKET_ID, SOURCE,
                  DESTINATION, 1, QoS::NORMAL, 0x4002),

        make_flit(FlitType::BODY, PACKET_ID, SOURCE,
                  DESTINATION, 2, QoS::NORMAL, 0x4003),

        make_flit(FlitType::TAIL, PACKET_ID, SOURCE,
                  DESTINATION, 3, QoS::NORMAL, 0x4004)
    };

    std::cout << "\nInjecting packet at PE0...\n";

    bool injection_success = true;

    for (const auto& flit : packet)
    {
        if (!traffic_channels[0].nb_write(flit))
        {
            injection_success = false;
            break;
        }
    }

    if (injection_success)
    {
        std::cout << "[PASS] Four flits injected into PE0.\n";
    }
    else
    {
        std::cout << "[FAIL] Packet injection failed.\n";
        all_passed = false;
    }

    // Run the mesh
    std::cout << "\nRunning NoC simulation...\n";
    sc_start(500, SC_NS);

    // Read packet at PE8
    std::cout << "\nChecking PE8 reception...\n";

    unsigned received_count = 0;
    bool data_integrity = true;

    Flit received_flit{};

    while (receive_channels[8].nb_read(received_flit))
    {
        if (received_count >= PACKET_LENGTH)
        {
            data_integrity = false;
            ++received_count;
            continue;
        }

        if (received_flit.lower != packet[received_count].lower ||
            received_flit.upper != packet[received_count].upper)
        {
            data_integrity = false;
        }

        ++received_count;
    }

    // Allow PE and router credit-return processes to settle
    sc_start(50, SC_NS);

    std::cout << "\n--- Packet Delivery ---\n";

    std::cout << "Expected flits: " << PACKET_LENGTH << "\n";
    std::cout << "Received flits: " << received_count << "\n";

    if (received_count == PACKET_LENGTH)
    {
        std::cout << "[PASS] All four flits received at PE8.\n";
    }
    else
    {
        std::cout << "[FAIL] Incorrect number of received flits.\n";
        all_passed = false;
    }

    if (data_integrity && received_count == PACKET_LENGTH)
    {
        std::cout << "[PASS] Packet contents and order preserved.\n";
    }
    else
    {
        std::cout << "[FAIL] Packet integrity error.\n";
        all_passed = false;
    }

    // Verify PE statistics
    std::cout << "\n--- Processing Element Statistics ---\n";

    std::cout << "PE0 transmitted flits: "
              << noc_system.get_pe_transmitted_flits(0) << "\n";

    std::cout << "PE8 received flits: "
              << noc_system.get_pe_received_flits(8) << "\n";

    std::cout << "PE0 available TX credits: "
              << noc_system.get_pe_tx_credits(0) << "/4\n";

    if (noc_system.get_pe_transmitted_flits(0) == PACKET_LENGTH &&
        noc_system.get_pe_received_flits(8) == PACKET_LENGTH)
    {
        std::cout << "[PASS] PE transmission and reception counters.\n";
    }
    else
    {
        std::cout << "[FAIL] PE counter mismatch.\n";
        all_passed = false;
    }

    if (noc_system.get_pe_tx_credits(0) == 4)
    {
        std::cout << "[PASS] PE0 injection credits restored.\n";
    }
    else
    {
        std::cout << "[FAIL] PE0 injection credits not restored.\n";
        all_passed = false;
    }

    // Verify all PE and router protocol errors
    std::cout << "\n--- Protocol Error Verification ---\n";

    for (int i = 0; i < 9; i++)
    {
        const unsigned pe_errors =
            noc_system.get_pe_protocol_errors(i);

        const unsigned router_errors =
            noc_system.get_router_protocol_errors(i);

        std::cout << "PE" << i << " errors: " << pe_errors
                  << " | Router R" << i
                  << " errors: " << router_errors << "\n";

        if (pe_errors != 0 || router_errors != 0)
        {
            all_passed = false;
        }
    }

    // Final result
    std::cout << "\n====================================\n";

    if (all_passed)
    {
        std::cout << " 3x3 SYSTEMC NOC TEST: PASS\n";
    }
    else
    {
        std::cout << " 3x3 SYSTEMC NOC TEST: FAIL\n";
    }

    std::cout << "====================================\n";

    return all_passed ? 0 : 1;
}

} // namespace case_systemc_noc_smoke

// Legacy case name retained; implementation uses the shared traffic engine.
namespace case_systemc_noc_traffic_sweep {
int entry(int argc,char** argv) {
    return traffic::entry(argc,argv);
}
} // namespace case_systemc_noc_traffic_sweep
// Legacy case name retained; implementation uses the shared traffic engine.
namespace case_systemc_noc_traffic_test {
int entry(int argc,char** argv) {
    (void)argc; (void)argv;
    traffic::Config cfg;
    cfg.mode=noc::RoutingMode::XY; cfg.pattern=noc::TrafficPattern::UNIFORM_RANDOM;
    cfg.probability=0.05; cfg.buffered_legacy=true;
    return traffic::run_traffic_test(cfg);
}
} // namespace case_systemc_noc_traffic_test
// Legacy case name retained; implementation uses the shared traffic engine.
namespace case_systemc_noc_uniform_random_latency {
int entry(int argc,char** argv) {
    traffic::Config cfg;
    if (argc>2) throw std::invalid_argument("Expected at most one routing argument");
    if (argc>1) {
        std::string mode=argv[1];
        if (mode=="west_first") cfg.mode=noc::RoutingMode::WEST_FIRST;
        else if (mode!="xy") throw std::invalid_argument("Invalid routing mode");
    }
    return traffic::run_traffic_test(cfg);
}
} // namespace case_systemc_noc_uniform_random_latency
// Legacy case name retained; implementation uses the shared traffic engine.
namespace case_systemc_noc_uniform_random_latency_010 {
int entry(int argc,char** argv) {
    traffic::Config cfg;
    if (argc>2) throw std::invalid_argument("Expected at most one routing argument");
    if (argc>1) {
        std::string mode=argv[1];
        if (mode=="west_first") cfg.mode=noc::RoutingMode::WEST_FIRST;
        else if (mode!="xy") throw std::invalid_argument("Invalid routing mode");
    }
    return traffic::run_traffic_test(cfg);
}
} // namespace case_systemc_noc_uniform_random_latency_010
// Legacy case name retained; implementation uses the shared traffic engine.
namespace case_systemc_noc_west_first_hotspot_latency {
int entry(int argc,char** argv) {
    (void)argc; (void)argv;
    traffic::Config cfg;
    cfg.mode=noc::RoutingMode::WEST_FIRST; cfg.pattern=noc::TrafficPattern::HOTSPOT;
    cfg.probability=0.05; cfg.buffered_legacy=false;
    return traffic::run_traffic_test(cfg);
}
} // namespace case_systemc_noc_west_first_hotspot_latency
// Legacy case name retained; implementation uses the shared traffic engine.
namespace case_systemc_noc_west_first_hotspot_test {
int entry(int argc,char** argv) {
    (void)argc; (void)argv;
    traffic::Config cfg;
    cfg.mode=noc::RoutingMode::WEST_FIRST; cfg.pattern=noc::TrafficPattern::HOTSPOT;
    cfg.probability=0.05; cfg.buffered_legacy=false;
    return traffic::run_traffic_test(cfg);
}
} // namespace case_systemc_noc_west_first_hotspot_test
// Legacy case name retained; implementation uses the shared traffic engine.
namespace case_systemc_noc_west_first_test {
int entry(int argc,char** argv) {
    (void)argc; (void)argv;
    traffic::Config cfg;
    cfg.mode=noc::RoutingMode::WEST_FIRST; cfg.pattern=noc::TrafficPattern::UNIFORM_RANDOM;
    cfg.probability=0.05; cfg.buffered_legacy=true;
    return traffic::run_traffic_test(cfg);
}
} // namespace case_systemc_noc_west_first_test
// Legacy case name retained; implementation uses the shared traffic engine.
namespace case_systemc_noc_west_first_transpose_test {
int entry(int argc,char** argv) {
    (void)argc; (void)argv;
    traffic::Config cfg;
    cfg.mode=noc::RoutingMode::WEST_FIRST; cfg.pattern=noc::TrafficPattern::TRANSPOSE;
    cfg.probability=0.05; cfg.buffered_legacy=true;
    return traffic::run_traffic_test(cfg);
}
} // namespace case_systemc_noc_west_first_transpose_test
// Legacy case name retained; implementation uses the shared traffic engine.
namespace case_systemc_noc_xy_hotspot_baseline {
int entry(int argc,char** argv) {
    (void)argc; (void)argv;
    traffic::Config cfg;
    cfg.mode=noc::RoutingMode::XY; cfg.pattern=noc::TrafficPattern::HOTSPOT;
    cfg.probability=0.05; cfg.buffered_legacy=false;
    return traffic::run_traffic_test(cfg);
}
} // namespace case_systemc_noc_xy_hotspot_baseline
// Legacy case name retained; implementation uses the shared traffic engine.
namespace case_systemc_noc_xy_hotspot_latency {
int entry(int argc,char** argv) {
    (void)argc; (void)argv;
    traffic::Config cfg;
    cfg.mode=noc::RoutingMode::XY; cfg.pattern=noc::TrafficPattern::HOTSPOT;
    cfg.probability=0.05; cfg.buffered_legacy=false;
    return traffic::run_traffic_test(cfg);
}
} // namespace case_systemc_noc_xy_hotspot_latency
// Original test source: src/systemc_router_smoke.cpp
namespace case_systemc_router_smoke {

using namespace sc_core;
using namespace noc;

int entry(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    std::cout << "\nStarting clocked SystemC Router test...\n";

    // 1. Clock and Reset

    sc_clock clk("clk", 10, SC_NS);
    sc_signal<bool> reset("reset");

    // 2. Input Channels (5 Ports)

    sc_fifo<Flit> in_local("in_local", 4);
    sc_fifo<Flit> in_north("in_north", 4);
    sc_fifo<Flit> in_east("in_east", 4);
    sc_fifo<Flit> in_south("in_south", 4);
    sc_fifo<Flit> in_west("in_west", 4);

    // 3. Output Channels (5 Ports)

    sc_fifo<Flit> out_local("out_local", 4);
    sc_fifo<Flit> out_north("out_north", 4);
    sc_fifo<Flit> out_east("out_east", 4);
    sc_fifo<Flit> out_south("out_south", 4);
    sc_fifo<Flit> out_west("out_west", 4);

    // 4. Instantiate Router R0

    SystemCRouter router("router_R0", 0, RoutingMode::XY);

    router.clk(clk);
    router.reset(reset);
    // Bind the current header's reverse credit channels (absent in the old smoke test).
    sc_vector<sc_fifo<unsigned>> credit_inputs("credit_inputs",5);
    sc_vector<sc_fifo<unsigned>> credit_outputs("credit_outputs",5);
    for (unsigned p=0;p<5;++p) {
        router.credit_in[p](credit_inputs[p]);
        router.credit_out[p](credit_outputs[p]);
    }

    // Bind input channels.
    router.in_flit[0](in_local);
    router.in_flit[1](in_north);
    router.in_flit[2](in_east);
    router.in_flit[3](in_south);
    router.in_flit[4](in_west);

    // Bind output channels.
    router.out_flit[0](out_local);
    router.out_flit[1](out_north);
    router.out_flit[2](out_east);
    router.out_flit[3](out_south);
    router.out_flit[4](out_west);

    // 5. Apply Reset

    reset.write(true);
    sc_start(20, SC_NS);

    reset.write(false);

    // TEST 1: LOCAL Input -> LOCAL Output

    std::cout << "\nTEST 1: LOCAL packet forwarding\n";

    // Destination is R0 itself.
    const std::array<Flit, 4> local_packet = {

        make_flit(
            FlitType::HEAD, 1, 0, 0, 0,
            QoS::NORMAL, 0x1111
        ),

        make_flit(
            FlitType::BODY, 1, 0, 0, 1,
            QoS::NORMAL, 0x2222
        ),

        make_flit(
            FlitType::BODY, 1, 0, 0, 2,
            QoS::NORMAL, 0x3333
        ),

        make_flit(
            FlitType::TAIL, 1, 0, 0, 3,
            QoS::NORMAL, 0x4444
        )
    };

    // Inject all four flits.
    for (const Flit& flit : local_packet) {

        if (!in_local.nb_write(flit)) {
            std::cerr << "[FAIL] LOCAL packet injection failed.\n";
            return 1;
        }
    }

    // Run the simulation for ten clock cycles.
    sc_start(100, SC_NS);

    // Check LOCAL output.
    std::size_t local_received = 0;
    Flit received{};

    while (out_local.nb_read(received)) {

        if (local_received >= local_packet.size()) {
            std::cerr << "[FAIL] Unexpected extra LOCAL flit.\n";
            return 1;
        }

        if (received.lower != local_packet[local_received].lower ||
            received.upper != local_packet[local_received].upper) {

            std::cerr << "[FAIL] LOCAL flit mismatch at index "
                      << local_received << ".\n";

            return 1;
        }

        ++local_received;
    }

    if (local_received != local_packet.size()) {

        std::cerr << "[FAIL] Expected 4 LOCAL flits, received "
                  << local_received << ".\n";

        return 1;
    }

    std::cout << "[PASS] Four flits injected successfully.\n";
    std::cout << "[PASS] All four flits exited through LOCAL output.\n";
    std::cout << "[PASS] LOCAL packet data integrity verified.\n";

    // TEST 2: LOCAL Input -> EAST Output

    std::cout << "\nTEST 2: EAST directional forwarding\n";

    // R0 = (0,0)
    // R1 = (1,0)
    // Destination is R1.
    const std::array<Flit, 4> east_packet = {

        make_flit(
            FlitType::HEAD, 2, 0, 1, 0,
            QoS::NORMAL, 0xAAAA
        ),

        make_flit(
            FlitType::BODY, 2, 0, 1, 1,
            QoS::NORMAL, 0xBBBB
        ),

        make_flit(
            FlitType::BODY, 2, 0, 1, 2,
            QoS::NORMAL, 0xCCCC
        ),

        make_flit(
            FlitType::TAIL, 2, 0, 1, 3,
            QoS::NORMAL, 0xDDDD
        )
    };

    // Inject the packet through LOCAL input.
    for (const Flit& flit : east_packet) {

        if (!in_local.nb_write(flit)) {
            std::cerr << "[FAIL] EAST packet injection failed.\n";
            return 1;
        }
    }

    // Allow ten more clock cycles.
    sc_start(100, SC_NS);

    // Check EAST output.
    std::size_t east_received = 0;

    while (out_east.nb_read(received)) {

        if (east_received >= east_packet.size()) {
            std::cerr << "[FAIL] Unexpected extra EAST flit.\n";
            return 1;
        }

        if (received.lower != east_packet[east_received].lower ||
            received.upper != east_packet[east_received].upper) {

            std::cerr << "[FAIL] EAST flit mismatch at index "
                      << east_received << ".\n";

            return 1;
        }

        ++east_received;
    }

    if (east_received != east_packet.size()) {

        std::cerr << "[FAIL] Expected 4 EAST flits, received "
                  << east_received << ".\n";

        return 1;
    }

    std::cout << "[PASS] Four flits forwarded through EAST output.\n";
    std::cout << "[PASS] EAST packet data integrity verified.\n";

    // 6. Final Protocol Error Check

    if (router.get_protocol_error_count() != 0) {

        std::cerr << "[FAIL] Router protocol errors detected: "
                  << router.get_protocol_error_count() << "\n";

        return 1;
    }

    std::cout << "[PASS] No router protocol errors.\n";

    std::cout << "\n====================================\n";
    std::cout << " SYSTEMC ROUTER TESTS: PASS\n";
    std::cout << "====================================\n";

    return 0;
}

} // namespace case_systemc_router_smoke

// Original test source: src/systemc_router_test.cpp
namespace case_systemc_router_test {

using namespace sc_core;
using namespace noc;
int entry(int, char**) {
    unsigned passed=0,failed=0;
    auto check=[&](bool condition,const char* label) {
        (condition?passed:failed)++;
        std::cout << (condition?"[PASS] ":"[FAIL] ") << label << '\n';
    };
    sc_clock clk("clk",10,SC_NS);
    sc_signal<bool> reset("reset");
    sc_vector<sc_fifo<Flit>> inputs("inputs",5);
    sc_vector<sc_fifo<Flit>> outputs("outputs");
    outputs.init(5,[](const char* name,std::size_t) { return new sc_fifo<Flit>(name,1); });
    sc_vector<sc_fifo<unsigned>> credit_in("credit_in",5),credit_out("credit_out",5);
    SystemCRouter router("router",4,RoutingMode::XY);
    router.clk(clk); router.reset(reset);
    for (unsigned p=0;p<5;++p) {
        router.in_flit[p](inputs[p]); router.out_flit[p](outputs[p]);
        router.credit_in[p](credit_in[p]); router.credit_out[p](credit_out[p]);
    }
    reset.write(true); sc_start(20,SC_NS); reset.write(false);
    const Flit head=make_flit(FlitType::HEAD,100,4,5,0,QoS::NORMAL,0x12345678);
    const Flit tail=make_flit(FlitType::TAIL,100,4,5,1,QoS::NORMAL,0x87654321);
    check(inputs[0].nb_write(head),"HEAD accepted into input transport FIFO");
    sc_start(40,SC_NS);
    check(outputs[2].num_available()==1,"HEAD appears at EAST output");
    check(inputs[0].nb_write(tail),"TAIL accepted into input transport FIFO");
    sc_start(80,SC_NS);
    check(outputs[2].num_available()==1,"Full EAST FIFO retains its one unread HEAD");
    Flit received{};
    bool got=outputs[2].nb_read(received);
    check(got && get_packet_id(received)==100 && get_flit_type(received)==FlitType::HEAD,
          "HEAD identity and type remain stable during downstream backpressure");
    check(got && received.lower==head.lower && received.upper==head.upper,
          "HEAD payload and all encoded bits preserved during stall");
    check(credit_in[2].nb_write(1),"HEAD dequeue notification sent upstream");
    sc_start(60,SC_NS);
    got=outputs[2].nb_read(received);
    check(got,"TAIL appears after HEAD is accepted");
    check(got && get_packet_id(received)==100,"TAIL has the correct packet ID");
    check(got && get_flit_type(received)==FlitType::TAIL,"Output flit type is TAIL");
    check(got && received.lower==tail.lower && received.upper==tail.upper,"TAIL encoded bits preserved");
    check(credit_in[2].nb_write(1),"TAIL dequeue notification sent upstream");
    sc_start(60,SC_NS);
    check(outputs[2].num_available()==0,"EAST output empty after TAIL acceptance");
    check(router.get_available_credits(Port::EAST)==4,"All EAST credits restored");
    check(router.get_protocol_error_count()==0,"No router protocol errors");
    std::cout << "Total Passed: " << passed << "\nTotal Failed: " << failed << '\n';
    return failed?1:0;
}

} // namespace case_systemc_router_test

// Original test source: src/systemc_test.cpp
namespace case_systemc_test {

using namespace sc_core;

int entry(int argc, char* argv[])
{
    std::cout << "SystemC Version: "
              << sc_version() << std::endl;

    sc_start(10, SC_NS);

    std::cout << "SystemC simulation completed!"
              << std::endl;

    return 0;
}
} // namespace case_systemc_test

// Original test source: src/systemc_traffic_generator_test.cpp
namespace case_systemc_traffic_generator_test {

using namespace sc_core;
using namespace noc;

// Validate generated packets

bool validate_packets(
    const std::vector<Flit>& flits,
    unsigned packet_length,
    unsigned expected_source)
{
    if (flits.empty() ||
        packet_length < 2 ||
        flits.size() % packet_length != 0)
    {
        return false;
    }

    for (std::size_t i = 0; i < flits.size(); i += packet_length)
    {
        const unsigned packet_id = get_packet_id(flits[i]);
        const unsigned destination = get_destination(flits[i]);

        for (unsigned j = 0; j < packet_length; ++j)
        {
            const Flit& flit = flits[i + j];

            if (!is_valid_flit(flit))
                return false;

            const FlitType expected_type =
                (j == 0) ? FlitType::HEAD :
                (j == packet_length - 1) ? FlitType::TAIL :
                FlitType::BODY;

            if (get_flit_type(flit) != expected_type)
                return false;

            if (get_source(flit) != expected_source)
                return false;

            if (get_sequence(flit) != j)
                return false;

            if (get_packet_id(flit) != packet_id)
                return false;

            if (get_destination(flit) != destination)
                return false;
        }
    }

    return true;
}

// Collect flits from all nine output channels

std::uint64_t collect_flits(
    sc_vector<sc_fifo<Flit>>& channels,
    unsigned packet_length,
    bool& all_valid)
{
    std::uint64_t total = 0;

    for (unsigned pe_id = 0; pe_id < 9; ++pe_id)
    {
        std::vector<Flit> received;
        Flit flit{};

        while (channels[pe_id].nb_read(flit))
        {
            received.push_back(flit);
        }

        total += received.size();

        if (!received.empty())
        {
            if (!validate_packets(
                    received,
                    packet_length,
                    pe_id))
            {
                all_valid = false;
            }
        }
    }

    return total;
}

// Main testbench

int entry(int argc, char* argv[])
{
    unsigned passed = 0;
    unsigned failed = 0;

    auto check = [&](bool condition, const char* description)
    {
        if (condition)
        {
            ++passed;
            std::cout << "[PASS] " << description << "\n";
        }
        else
        {
            ++failed;
            std::cout << "[FAIL] " << description << "\n";
        }
    };

    std::cout << "\n====================================\n";
    std::cout << " SYSTEMC TRAFFIC SCHEDULER TEST\n";
    std::cout << "====================================\n";

    // Initialize clock, reset and generator

    sc_clock clk("clk", 10, SC_NS);
    sc_signal<bool> reset("reset");

    SystemCTrafficGenerator generator(
        "generator",
        TrafficPattern::UNIFORM_RANDOM,
        1.0,
        101);

    generator.clk(clk);
    generator.reset(reset);

    // Create nine output FIFOs
    sc_vector<sc_fifo<Flit>> output_channels("output_channels");

    output_channels.init(
        9,
        [](const char* name, std::size_t)
        {
            return new sc_fifo<Flit>(name, 64);
        });

    // Connect generator outputs
    for (unsigned i = 0; i < 9; ++i)
    {
        generator.pe_traffic_out[i](output_channels[i]);
    }

    // Apply reset and verify before releasing it

    reset.write(true);
    sc_start(20, SC_NS);

    std::cout << "\n[TEST 1] Reset verification\n";

    check(
        generator.get_generated_packets() == 0,
        "Generated packet counter reset");

    check(
        generator.get_completed_packets() == 0,
        "Completed packet counter reset");

    check(
        generator.get_injected_flits() == 0,
        "Injected flit counter reset");

    check(
        generator.get_injection_opportunities() == 0,
        "Injection opportunity counter reset");

    // IMPORTANT:
    // Configure the generator while reset is still asserted.
    // Do not advance simulation after releasing reset just
    // to configure the packet length.

    generator.set_packet_length_range(4, 4);
    generator.set_injection_probability(1.0);

    // PHASE 1: FOUR-FLIT PACKETS

    std::cout << "\n[TEST 2] Four-flit packet generation\n";

    // Release reset only after configuration
    reset.write(false);

    const std::uint64_t generated_before_4 =
        generator.get_generated_packets();

    const std::uint64_t completed_before_4 =
        generator.get_completed_packets();

    const std::uint64_t injected_before_4 =
        generator.get_injected_flits();

    // Generate four-flit packets for 100 ns
    sc_start(100, SC_NS);

    const std::uint64_t generated_at_cutoff =
        generator.get_generated_packets();

    // Stop starting new packets
    generator.set_injection_probability(0.0);

    // Allow all active packets to finish
    sc_start(100, SC_NS);

    const std::uint64_t generated_after_4 =
        generator.get_generated_packets();

    const std::uint64_t completed_after_4 =
        generator.get_completed_packets();

    const std::uint64_t injected_after_4 =
        generator.get_injected_flits();

    const std::uint64_t generated_4 =
        generated_after_4 - generated_before_4;

    const std::uint64_t completed_4 =
        completed_after_4 - completed_before_4;

    const std::uint64_t injected_4 =
        injected_after_4 - injected_before_4;

    bool four_flit_valid = true;

    const std::uint64_t four_flit_total =
        collect_flits(
            output_channels,
            4,
            four_flit_valid);

    // Four-flit diagnostics
    std::cout << "\n[DEBUG] Four-flit phase\n";

    std::cout << "Generated packets: "
              << generated_4 << "\n";

    std::cout << "Completed packets: "
              << completed_4 << "\n";

    std::cout << "Injected flits: "
              << injected_4 << "\n";

    std::cout << "Collected flits: "
              << four_flit_total << "\n";

    std::cout << "Expected flits: "
              << generated_4 * 4 << "\n";

    std::cout << "Format validation: "
              << (four_flit_valid ? "VALID" : "INVALID")
              << "\n";

    // Four-flit verification
    check(
        generated_4 > 0,
        "Four-flit packets generated");

    check(
        generated_4 == completed_4,
        "All four-flit packets completed");

    check(
        generated_at_cutoff >= generated_before_4 &&
        generated_at_cutoff <= generated_after_4,
        "Generated packet count is consistent");

    check(
        four_flit_valid &&
        four_flit_total == injected_4,
        "Four-flit packet format and output count verified");

    check(
        injected_4 == generated_4 * 4,
        "Exactly four flits injected per generated packet");

    // PHASE 2: EIGHT-FLIT PACKETS

    std::cout << "\n[TEST 3] Eight-flit packet generation\n";

    // All four-flit packets have completed.
    // Change packet length only after the first phase drains.

    generator.set_packet_length_range(8, 8);
    generator.set_injection_probability(1.0);

    const std::uint64_t generated_before_8 =
        generator.get_generated_packets();

    const std::uint64_t completed_before_8 =
        generator.get_completed_packets();

    const std::uint64_t injected_before_8 =
        generator.get_injected_flits();

    // Generate eight-flit packets
    sc_start(100, SC_NS);

    // Stop starting new packets
    generator.set_injection_probability(0.0);

    // Allow active packets to finish
    sc_start(100, SC_NS);

    const std::uint64_t generated_after_8 =
        generator.get_generated_packets();

    const std::uint64_t completed_after_8 =
        generator.get_completed_packets();

    const std::uint64_t injected_after_8 =
        generator.get_injected_flits();

    const std::uint64_t generated_8 =
        generated_after_8 - generated_before_8;

    const std::uint64_t completed_8 =
        completed_after_8 - completed_before_8;

    const std::uint64_t injected_8 =
        injected_after_8 - injected_before_8;

    bool eight_flit_valid = true;

    const std::uint64_t eight_flit_total =
        collect_flits(
            output_channels,
            8,
            eight_flit_valid);

    // Eight-flit diagnostics
    std::cout << "\n[DEBUG] Eight-flit phase\n";

    std::cout << "Generated packets: "
              << generated_8 << "\n";

    std::cout << "Completed packets: "
              << completed_8 << "\n";

    std::cout << "Injected flits: "
              << injected_8 << "\n";

    std::cout << "Collected flits: "
              << eight_flit_total << "\n";

    std::cout << "Expected flits: "
              << generated_8 * 8 << "\n";

    std::cout << "Format validation: "
              << (eight_flit_valid ? "VALID" : "INVALID")
              << "\n";

    // Eight-flit verification
    check(
        generated_8 > 0,
        "Eight-flit packets generated");

    check(
        generated_8 == completed_8,
        "All eight-flit packets completed");

    check(
        eight_flit_valid &&
        eight_flit_total == injected_8,
        "Eight-flit packet format and output count verified");

    check(
        injected_8 == generated_8 * 8,
        "Exactly eight flits injected per generated packet");

    // FINAL STATISTICS

    std::cout << "\n--- Scheduler Statistics ---\n";

    std::cout << "Generated packets: "
              << generator.get_generated_packets() << "\n";

    std::cout << "Completed packets: "
              << generator.get_completed_packets() << "\n";

    std::cout << "Injected flits: "
              << generator.get_injected_flits() << "\n";

    std::cout << "Injection opportunities: "
              << generator.get_injection_opportunities() << "\n";

    std::cout << "\n====================================\n";

    std::cout << "Total Passed: "
              << passed << "\n";

    std::cout << "Total Failed: "
              << failed << "\n";

    if (failed == 0)
    {
        std::cout << "SYSTEMC TRAFFIC SCHEDULER TEST: PASS\n";
    }
    else
    {
        std::cout << "SYSTEMC TRAFFIC SCHEDULER TEST: FAIL\n";
    }

    std::cout << "====================================\n";

    return (failed == 0) ? 0 : 1;
}

} // namespace case_systemc_traffic_generator_test

// Original test source: src/systemc_two_router_smoke.cpp
namespace case_systemc_two_router_smoke {

using namespace sc_core;
using namespace noc;

int entry(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    std::cout << "\n====================================\n";
    std::cout << " TWO-ROUTER SYSTEMC TEST\n";
    std::cout << "====================================\n";

    // 1. Clock and reset

    sc_clock clk("clk", 10, SC_NS);
    sc_signal<bool> reset("reset");

    // 2. Router instances

    SystemCRouter router0("router_R0", 0, RoutingMode::XY);
    SystemCRouter router1("router_R1", 1, RoutingMode::XY);

    router0.clk(clk);
    router0.reset(reset);

    router1.clk(clk);
    router1.reset(reset);

    // 3. Flit transport channels

    sc_vector<sc_fifo<Flit>> r0_in_channels(
        "r0_in_channels", 5
    );

    sc_vector<sc_fifo<Flit>> r0_out_channels(
        "r0_out_channels", 5
    );

    sc_vector<sc_fifo<Flit>> r1_in_channels(
        "r1_in_channels", 5
    );

    sc_vector<sc_fifo<Flit>> r1_out_channels(
        "r1_out_channels", 5
    );

    // 4. Credit-return channels

    sc_vector<sc_fifo<unsigned>> r0_credit_in(
        "r0_credit_in", 5
    );

    sc_vector<sc_fifo<unsigned>> r0_credit_out(
        "r0_credit_out", 5
    );

    sc_vector<sc_fifo<unsigned>> r1_credit_in(
        "r1_credit_in", 5
    );

    sc_vector<sc_fifo<unsigned>> r1_credit_out(
        "r1_credit_out", 5
    );

// 5. Bind R0 flit interfaces

for (std::size_t i = 0; i < 5; ++i) {

    // R0 EAST receives from R1 WEST.
    if (i == static_cast<std::size_t>(Port::EAST)) {
        router0.in_flit[i](
            r1_out_channels[static_cast<std::size_t>(Port::WEST)]
        );
    }
    else {
        router0.in_flit[i](r0_in_channels[i]);
    }

    // R0 EAST transmits to R1 WEST.
    router0.out_flit[i](r0_out_channels[i]);
}

// 6. Bind R1 flit interfaces

for (std::size_t i = 0; i < 5; ++i) {

    // R1 WEST receives from R0 EAST.
    if (i == static_cast<std::size_t>(Port::WEST)) {
        router1.in_flit[i](
            r0_out_channels[static_cast<std::size_t>(Port::EAST)]
        );
    }
    else {
        router1.in_flit[i](r1_in_channels[i]);
    }

    // R1 WEST transmits to R0 EAST.
    router1.out_flit[i](r1_out_channels[i]);
}

    // 7. Correct credit channel bindings

    for (std::size_t i = 0; i < 5; ++i) {

        // R0 receives credits for EAST output from R1 WEST.
        if (i == static_cast<std::size_t>(Port::EAST)) {
            router0.credit_in[i](r0_credit_in[i]);
        }
        else {
            router0.credit_in[i](r0_credit_in[i]);
        }

        // R0 returns credits for its EAST input to R1 WEST.
        if (i == static_cast<std::size_t>(Port::EAST)) {
            router0.credit_out[i](r1_credit_in[
                static_cast<std::size_t>(Port::WEST)
            ]);
        }
        else {
            router0.credit_out[i](r0_credit_out[i]);
        }
    }

    // 8. Bind R1 credit interfaces

    for (std::size_t i = 0; i < 5; ++i) {

        // R1 receives credits for WEST output from R0 EAST.
        if (i == static_cast<std::size_t>(Port::WEST)) {
            router1.credit_in[i](r1_credit_in[i]);
        }
        else {
            router1.credit_in[i](r1_credit_in[i]);
        }

        // R1 returns credits for its WEST input to R0 EAST.
        if (i == static_cast<std::size_t>(Port::WEST)) {
            router1.credit_out[i](r0_credit_in[
                static_cast<std::size_t>(Port::EAST)
            ]);
        }
        else {
            router1.credit_out[i](r1_credit_out[i]);
        }
    }

    // 9. Reset

    reset.write(true);
    sc_start(20, SC_NS);
    reset.write(false);

    std::cout << "\n[INFO] R0 and R1 initialized.\n";

    // 10. Create a four-flit packet

    // Source      = R0 (ID 0)
    // Destination = R1 (ID 1)
    // Path        = R0 EAST -> R1 WEST -> R1 LOCAL

    const std::array<Flit, 4> packet = {

        make_flit(
            FlitType::HEAD, 10, 0, 1, 0,
            QoS::NORMAL, 0xAAAA
        ),

        make_flit(
            FlitType::BODY, 10, 0, 1, 1,
            QoS::NORMAL, 0xBBBB
        ),

        make_flit(
            FlitType::BODY, 10, 0, 1, 2,
            QoS::NORMAL, 0xCCCC
        ),

        make_flit(
            FlitType::TAIL, 10, 0, 1, 3,
            QoS::NORMAL, 0xDDDD
        )
    };

    // 11. Inject packet into R0 LOCAL input

    std::cout << "\nInjecting packet into R0 LOCAL input...\n";

    for (const Flit& flit : packet) {

        if (!r0_in_channels[
                static_cast<std::size_t>(Port::LOCAL)
            ].nb_write(flit)) {

            std::cerr << "[FAIL] Packet injection failed.\n";
            return 1;
        }
    }

    std::cout << "[PASS] Four flits injected into R0.\n";

    // 12. Run the two-router simulation

    sc_start(300, SC_NS);

    // 13. Verify R1 LOCAL output

    std::cout << "\nChecking R1 LOCAL output...\n";

    std::size_t received_count = 0;
    Flit received{};

    while (r1_out_channels[
        static_cast<std::size_t>(Port::LOCAL)
    ].nb_read(received)) {

        if (received_count >= packet.size()) {
            std::cerr << "[FAIL] Unexpected extra flit.\n";
            return 1;
        }

        if (received.lower != packet[received_count].lower ||
            received.upper != packet[received_count].upper) {

            std::cerr << "[FAIL] Flit mismatch at index "
                      << received_count << ".\n";

            return 1;
        }

        ++received_count;
    }

    if (received_count != packet.size()) {

        std::cerr << "[FAIL] Expected 4 flits, received "
                  << received_count << ".\n";

        return 1;
    }

    std::cout << "[PASS] All four flits received at R1 LOCAL.\n";
    std::cout << "[PASS] Packet contents preserved.\n";

    // 14. Verify credit return

    const std::size_t remaining_credits =
        router0.get_available_credits(Port::EAST);

    std::cout << "\nChecking R0 EAST credits...\n";
    std::cout << "Available credits: "
              << remaining_credits << "/4\n";

    if (remaining_credits != RouterCore::FIFO_DEPTH) {

        std::cerr << "[FAIL] Credits were not fully restored.\n";
        return 1;
    }

    std::cout << "[PASS] All four EAST credits returned.\n";

    // 15. Protocol error check

    if (router0.get_protocol_error_count() != 0) {

        std::cerr << "[FAIL] R0 protocol errors: "
                  << router0.get_protocol_error_count() << "\n";

        return 1;
    }

    if (router1.get_protocol_error_count() != 0) {

        std::cerr << "[FAIL] R1 protocol errors: "
                  << router1.get_protocol_error_count() << "\n";

        return 1;
    }

    std::cout << "[PASS] R0 protocol errors: 0\n";
    std::cout << "[PASS] R1 protocol errors: 0\n";

    // 16. Final result

    std::cout << "\n====================================\n";
    std::cout << " TWO-ROUTER SYSTEMC TEST: PASS\n";
    std::cout << "====================================\n";

    return 0;
}

} // namespace case_systemc_two_router_smoke

// Original test source: src/systemc_waveform_demo.cpp
namespace case_systemc_waveform_demo {

using namespace sc_core;

namespace {

constexpr unsigned PACKET_FLITS = 4;
constexpr int ROUTER_ID = 6;
constexpr unsigned BACKGROUND_PACKET_ID = 0x100;
constexpr unsigned TARGET_PACKET_ID = 0x42;
constexpr unsigned FIFO_DEPTH = noc::RouterCore::FIFO_DEPTH;

class RouterWaveformBench : public sc_module {
    SC_HAS_PROCESS(RouterWaveformBench);
public:
    sc_in<bool> clk{"clk"};
    sc_in<bool> reset{"reset"};

    // Common timing and packet-transfer signals.
    sc_signal<unsigned> cycle{"cycle"};
    sc_signal<bool> input_valid{"input_valid"};
    sc_signal<unsigned> input_flit_type{"input_flit_type"};
    sc_signal<unsigned> input_sequence{"input_sequence"};
    sc_signal<unsigned> input_packet_id{"input_packet_id"};
    sc_signal<bool> output_valid{"output_valid"};
    sc_signal<unsigned> output_port{"output_port"};
    sc_signal<unsigned> output_flit_type{"output_flit_type"};
    sc_signal<unsigned> output_sequence{"output_sequence"};
    sc_signal<unsigned> output_packet_id{"output_packet_id"};

    // Credit-flow signals.
    sc_signal<unsigned> east_available_credits{"east_available_credits"};
    sc_signal<unsigned> south_available_credits{"south_available_credits"};
    sc_signal<unsigned> east_credits_consumed{"east_credits_consumed"};
    sc_signal<bool> east_credit_return_request{"east_credit_return_request"};
    sc_signal<unsigned> local_fifo_occupancy{"local_fifo_occupancy"};

    // Congestion and routing-decision signals.
    sc_signal<bool> congestion_active{"congestion_active"};
    sc_signal<bool> target_head_valid{"target_head_valid"};
    sc_signal<bool> east_candidate_legal{"east_candidate_legal"};
    sc_signal<bool> south_candidate_legal{"south_candidate_legal"};
    sc_signal<unsigned> selected_output{"selected_output"};
    sc_signal<bool> adaptive_alternative_selected{"adaptive_alternative_selected"};
    sc_signal<bool> head_route_committed{"head_route_committed"};

private:
    noc::RouterCore router;
    unsigned cycle_count = 0;

    void sample_state()
    {
        const unsigned east = static_cast<unsigned>(
            router.get_available_credits(noc::Port::EAST));
        const unsigned south = static_cast<unsigned>(
            router.get_available_credits(noc::Port::SOUTH));

        cycle.write(cycle_count);
        east_available_credits.write(east);
        south_available_credits.write(south);
        east_credits_consumed.write(FIFO_DEPTH - east);
        local_fifo_occupancy.write(static_cast<unsigned>(
            router.get_fifo_occupancy(noc::Port::LOCAL)));
        congestion_active.write(east == 0);
    }

    void wait_one_cycle()
    {
        wait(clk.posedge_event());
        ++cycle_count;
    }

    bool transfer_background_flit(unsigned seq)
    {
        noc::FlitType type = noc::FlitType::BODY;
        if (seq == 0) type = noc::FlitType::HEAD;
        if (seq == PACKET_FLITS - 1) type = noc::FlitType::TAIL;

        const noc::Flit flit = noc::make_flit(
            type,
            BACKGROUND_PACKET_ID,
            ROUTER_ID,
            8,
            static_cast<uint8_t>(seq),
            noc::QoS::NORMAL,
            0xB6000000u | seq);

        wait_one_cycle();
        input_valid.write(true);
        input_flit_type.write(static_cast<unsigned>(type));
        input_sequence.write(seq);
        input_packet_id.write(BACKGROUND_PACKET_ID);

        if (!router.offer_flit(noc::Port::LOCAL, flit)) {
            std::cerr << "[FAIL] Background flit offer failed at seq " << seq << "\n";
            return false;
        }

        // First core tick accepts the offered ingress flit.
        router.tick();
        sample_state();

        wait_one_cycle();
        input_valid.write(false);

        // Second core tick routes and transfers the flit.
        const auto result = router.tick();
        const std::size_t east = static_cast<std::size_t>(noc::Port::EAST);
        const bool sent_east = result.output_valid[east];

        output_valid.write(sent_east);
        if (sent_east) {
            output_port.write(static_cast<unsigned>(noc::Port::EAST));
            output_flit_type.write(static_cast<unsigned>(
                noc::get_flit_type(result.output_flits[east])));
            output_sequence.write(noc::get_sequence(result.output_flits[east]));
            output_packet_id.write(noc::get_packet_id(result.output_flits[east]));
        }

        sample_state();
        wait_one_cycle();
        output_valid.write(false);
        sample_state();
        return sent_east;
    }

    void run()
    {
        // Wait until reset is deasserted before starting the router experiment.
        wait(reset.negedge_event());
        sample_state();

        std::cout << "[WAVEFORM] Starting SystemC RouterCore trace experiment.\n";

        // Phase 1: send four background flits EAST and consume all four EAST credits.
        for (unsigned seq = 0; seq < PACKET_FLITS; ++seq) {
            if (!transfer_background_flit(seq)) {
                std::cerr << "[FAIL] Background EAST transfer failed.\n";
                sc_stop();
                return;
            }
        }

        // Advance the final registered forward-credit event so the
        // downstream occupancy is fully visible before dequeue notifications.
        wait_one_cycle();
        router.tick();
        sample_state();

        const unsigned east_before = static_cast<unsigned>(
            router.get_available_credits(noc::Port::EAST));
        const unsigned south_before = static_cast<unsigned>(
            router.get_available_credits(noc::Port::SOUTH));

        if (east_before != 0 || south_before != FIFO_DEPTH) {
            std::cerr << "[FAIL] Expected EAST=0 and SOUTH=" << FIFO_DEPTH
                      << " credits; observed EAST=" << east_before
                      << " SOUTH=" << south_before << "\n";
            sc_stop();
            return;
        }

        std::cout << "[PASS] Background packet exhausted EAST credits.\n";

        // Phase 2: target HEAD has two legal candidates; EAST is blocked, SOUTH is free.
        const noc::Flit target_head = noc::make_flit(
            noc::FlitType::HEAD,
            TARGET_PACKET_ID,
            ROUTER_ID,
            4,
            0,
            noc::QoS::NORMAL,
            0xA5000000u);

        wait_one_cycle();
        input_valid.write(true);
        input_flit_type.write(static_cast<unsigned>(noc::FlitType::HEAD));
        input_sequence.write(0);
        input_packet_id.write(TARGET_PACKET_ID);
        target_head_valid.write(true);

        if (!router.offer_flit(noc::Port::LOCAL, target_head)) {
            std::cerr << "[FAIL] Target HEAD offer failed.\n";
            sc_stop();
            return;
        }

        router.tick();
        sample_state();

        wait_one_cycle();
        input_valid.write(false);
        const auto target_result = router.tick();

        const std::size_t east_index = static_cast<std::size_t>(noc::Port::EAST);
        const std::size_t south_index = static_cast<std::size_t>(noc::Port::SOUTH);
        const bool selected_east = target_result.output_valid[east_index];
        const bool selected_south = target_result.output_valid[south_index];

        output_valid.write(selected_east || selected_south);
        if (selected_east || selected_south) {
            const std::size_t selected = selected_south ? south_index : east_index;
            output_port.write(static_cast<unsigned>(selected));
            output_flit_type.write(static_cast<unsigned>(
                noc::get_flit_type(target_result.output_flits[selected])));
            output_sequence.write(noc::get_sequence(target_result.output_flits[selected]));
            output_packet_id.write(noc::get_packet_id(target_result.output_flits[selected]));
            selected_output.write(static_cast<unsigned>(selected));
        }

        const auto& trace = router.get_routing_trace();
        bool adaptive = false;
        bool east_legal = false;
        bool south_legal = false;
        if (!trace.empty()) {
            const auto& decision = trace.back();
            adaptive = decision.adaptive_alternative;
            east_legal = decision.legal_candidates[east_index];
            south_legal = decision.legal_candidates[south_index];
            head_route_committed.write(true);
        }

        east_candidate_legal.write(east_legal);
        south_candidate_legal.write(south_legal);
        adaptive_alternative_selected.write(adaptive);
        sample_state();

        if (!selected_south || selected_east || !south_legal) {
            std::cerr << "[FAIL] Congestion fallback did not select legal SOUTH output.\n";
            sc_stop();
            return;
        }

        std::cout << "[PASS] Target HEAD selected SOUTH while EAST had zero credits.\n";

        wait_one_cycle();
        output_valid.write(false);
        head_route_committed.write(false);
        target_head_valid.write(false);
        sample_state();

        // Phase 3: model downstream dequeue events and observe the registered credit return.
        for (unsigned i = 0; i < PACKET_FLITS; ++i) {
            wait_one_cycle();
            east_credit_return_request.write(false);
            const bool accepted = router.notify_downstream_dequeue(noc::Port::EAST);
            east_credit_return_request.write(accepted);
            router.tick();
            sample_state();
        }

        // Allow the registered return pipeline to complete.
        for (unsigned i = 0; i < 6; ++i) {
            wait_one_cycle();
            router.tick();
            sample_state();
        }

        if (router.get_available_credits(noc::Port::EAST) != FIFO_DEPTH) {
            std::cerr << "[FAIL] EAST credits did not return to the initial depth.\n";
            sc_stop();
            return;
        }

        std::cout << "[PASS] EAST credits returned through the registered pipeline.\n";
        std::cout << "[PASS] Router waveform experiment completed.\n";
        sc_stop();
    }

public:
    explicit RouterWaveformBench(sc_module_name name)
        : sc_module(name), router(ROUTER_ID, noc::RoutingMode::WEST_FIRST)
    {
        SC_THREAD(run);
    }
};

} // namespace

int entry(int, char**)
{
    // No explicit time-unit setter is required: all simulation times below use sc_time(..., SC_NS).

    sc_clock clk("clk", sc_time(10, SC_NS));
    sc_signal<bool> reset("reset");

    RouterWaveformBench bench("bench");
    bench.clk(clk);
    bench.reset(reset);

    sc_trace_file* packet_vcd = sc_create_vcd_trace_file(
        "results/waveforms/packet_transmission");
    sc_trace_file* credit_vcd = sc_create_vcd_trace_file(
        "results/waveforms/credit_flow_control");
    sc_trace_file* congestion_vcd = sc_create_vcd_trace_file(
        "results/waveforms/congestion_routing");

    if (!packet_vcd || !credit_vcd || !congestion_vcd) {
        std::cerr << "[FAIL] Could not create one or more VCD files.\n";
        if (packet_vcd) sc_close_vcd_trace_file(packet_vcd);
        if (credit_vcd) sc_close_vcd_trace_file(credit_vcd);
        if (congestion_vcd) sc_close_vcd_trace_file(congestion_vcd);
        return 1;
    }

    // Packet transmission waveform.
    sc_trace(packet_vcd, clk, "clk");
    sc_trace(packet_vcd, reset, "reset");
    sc_trace(packet_vcd, bench.cycle, "cycle");
    sc_trace(packet_vcd, bench.input_valid, "input_valid");
    sc_trace(packet_vcd, bench.input_flit_type, "input_flit_type");
    sc_trace(packet_vcd, bench.input_sequence, "input_sequence");
    sc_trace(packet_vcd, bench.input_packet_id, "input_packet_id");
    sc_trace(packet_vcd, bench.output_valid, "output_valid");
    sc_trace(packet_vcd, bench.output_port, "output_port");
    sc_trace(packet_vcd, bench.output_flit_type, "output_flit_type");
    sc_trace(packet_vcd, bench.output_sequence, "output_sequence");
    sc_trace(packet_vcd, bench.output_packet_id, "output_packet_id");

    // Credit-based flow-control waveform.
    sc_trace(credit_vcd, clk, "clk");
    sc_trace(credit_vcd, reset, "reset");
    sc_trace(credit_vcd, bench.cycle, "cycle");
    sc_trace(credit_vcd, bench.east_available_credits, "east_available_credits");
    sc_trace(credit_vcd, bench.south_available_credits, "south_available_credits");
    sc_trace(credit_vcd, bench.east_credits_consumed, "east_credits_consumed");
    sc_trace(credit_vcd, bench.east_credit_return_request, "east_credit_return_request");
    sc_trace(credit_vcd, bench.local_fifo_occupancy, "local_fifo_occupancy");

    // Congestion-aware routing waveform.
    sc_trace(congestion_vcd, clk, "clk");
    sc_trace(congestion_vcd, reset, "reset");
    sc_trace(congestion_vcd, bench.cycle, "cycle");
    sc_trace(congestion_vcd, bench.congestion_active, "congestion_active");
    sc_trace(congestion_vcd, bench.target_head_valid, "target_head_valid");
    sc_trace(congestion_vcd, bench.east_available_credits, "east_available_credits");
    sc_trace(congestion_vcd, bench.south_available_credits, "south_available_credits");
    sc_trace(congestion_vcd, bench.east_candidate_legal, "east_candidate_legal");
    sc_trace(congestion_vcd, bench.south_candidate_legal, "south_candidate_legal");
    sc_trace(congestion_vcd, bench.selected_output, "selected_output");
    sc_trace(congestion_vcd, bench.adaptive_alternative_selected, "adaptive_alternative_selected");
    sc_trace(congestion_vcd, bench.head_route_committed, "head_route_committed");

    reset.write(true);
    sc_start(sc_time(20, SC_NS));
    reset.write(false);
    sc_start(sc_time(1000, SC_NS));

    sc_close_vcd_trace_file(packet_vcd);
    sc_close_vcd_trace_file(credit_vcd);
    sc_close_vcd_trace_file(congestion_vcd);

    std::cout << "[PASS] VCD files written to results/waveforms/.\n";
    return 0;
}

} // namespace case_systemc_waveform_demo

// Original test source: src/traffic_generator_test.cpp
namespace case_traffic_generator_test {

using namespace noc;

int entry()
{
    unsigned passed = 0;
    unsigned failed = 0;

    auto check = [&](bool condition, const char* description)
    {
        if (condition)
        {
            ++passed;
            std::cout << "[PASS] " << description << "\n";
        }
        else
        {
            ++failed;
            std::cout << "[FAIL] " << description << "\n";
        }
    };

    std::cout << "\n====================================\n";
    std::cout << " TRAFFIC GENERATOR TEST\n";
    std::cout << "====================================\n\n";

    // TEST 1: Uniform Random destination
    std::cout << "[TEST 1] Uniform Random Traffic\n";

    TrafficGenerator uniform1(
        TrafficPattern::UNIFORM_RANDOM, 101);

    TrafficGenerator uniform2(
        TrafficPattern::UNIFORM_RANDOM, 101);

    bool uniform_valid = true;
    bool uniform_reproducible = true;

    for (unsigned i = 0; i < 100; ++i)
    {
        const unsigned source = i % 9;

        const unsigned destination1 =
            uniform1.select_destination(source);

        const unsigned destination2 =
            uniform2.select_destination(source);

        if (destination1 >= 9 || destination1 == source)
        {
            uniform_valid = false;
        }

        if (destination1 != destination2)
        {
            uniform_reproducible = false;
        }
    }

    check(uniform_valid,
          "Uniform Random selects a valid non-local destination");

    check(uniform_reproducible,
          "Uniform Random is reproducible with the same seed");

    // TEST 2: Transpose destination mapping
    std::cout << "\n[TEST 2] Transpose Traffic\n";

    TrafficGenerator transpose(
        TrafficPattern::TRANSPOSE, 202);

    const unsigned expected_destinations[9] =
    {
        0, 3, 6,
        1, 4, 7,
        2, 5, 8
    };

    bool transpose_valid = true;

    for (unsigned source = 0; source < 9; ++source)
    {
        if (transpose.select_destination(source) !=
            expected_destinations[source])
        {
            transpose_valid = false;
        }
    }

    check(transpose_valid,
          "Transpose destination mapping is correct");

    // TEST 3: Hotspot destination
    std::cout << "\n[TEST 3] Hotspot Traffic\n";

    TrafficGenerator hotspot(
        TrafficPattern::HOTSPOT, 303, 4);

    bool hotspot_valid = true;

    for (unsigned source = 0; source < 9; ++source)
    {
        if (hotspot.select_destination(source) != 4)
        {
            hotspot_valid = false;
        }
    }

    check(hotspot_valid,
          "All sources select hotspot router R4");

    hotspot.set_hotspot(8);

    check(hotspot.select_destination(0) == 8,
          "Hotspot destination can be changed to R8");

    // TEST 4: Four-flit packet generation
    std::cout << "\n[TEST 4] Four-Flit Packet Generation\n";

    TrafficGenerator packet_generator(
        TrafficPattern::HOTSPOT, 404, 8);

    std::vector<Flit> packet4 =
        packet_generator.generate_packet(0, 40, 4);

    bool packet4_valid = (packet4.size() == 4);

    for (unsigned i = 0; i < packet4.size(); ++i)
    {
        if (!is_valid_flit(packet4[i]))
        {
            packet4_valid = false;
        }
    }

    check(packet4_valid,
          "Four-flit packet generated with valid flits");

    bool packet4_format = true;

    const Flit expected_head =
        make_flit(FlitType::HEAD, 40, 0, 8,
                  0, QoS::NORMAL, 0x2800);

    const Flit expected_body1 =
        make_flit(FlitType::BODY, 40, 0, 8,
                  1, QoS::NORMAL, 0x2801);

    const Flit expected_body2 =
        make_flit(FlitType::BODY, 40, 0, 8,
                  2, QoS::NORMAL, 0x2802);

    const Flit expected_tail =
        make_flit(FlitType::TAIL, 40, 0, 8,
                  3, QoS::NORMAL, 0x2803);

    const Flit expected_packet4[4] =
    {
        expected_head,
        expected_body1,
        expected_body2,
        expected_tail
    };

    for (unsigned i = 0; i < 4; ++i)
    {
        if (packet4[i].lower != expected_packet4[i].lower ||
            packet4[i].upper != expected_packet4[i].upper)
        {
            packet4_format = false;
        }
    }

    check(packet4_format,
          "Four-flit packet has correct HEAD/BODY/TAIL fields");

    // TEST 5: Eight-flit packet generation
    std::cout << "\n[TEST 5] Eight-Flit Packet Generation\n";

    std::vector<Flit> packet8 =
        packet_generator.generate_packet(1, 41, 8);

    bool packet8_valid = (packet8.size() == 8);

    for (const auto& flit : packet8)
    {
        if (!is_valid_flit(flit))
        {
            packet8_valid = false;
        }
    }

    check(packet8_valid,
          "Eight-flit packet generated with valid flits");

    // TEST 6: Injection probability endpoints
    std::cout << "\n[TEST 6] Injection Probability\n";

    TrafficGenerator probability_generator(
        TrafficPattern::UNIFORM_RANDOM, 505);

    bool zero_probability = true;
    bool full_probability = true;

    for (unsigned i = 0; i < 100; ++i)
    {
        if (probability_generator.should_inject(0.0))
        {
            zero_probability = false;
        }

        if (!probability_generator.should_inject(1.0))
        {
            full_probability = false;
        }
    }

    check(zero_probability,
          "Injection probability 0.0 never injects");

    check(full_probability,
          "Injection probability 1.0 always injects");

    // TEST 7: Invalid input handling
    std::cout << "\n[TEST 7] Invalid Input Handling\n";

    bool invalid_source_caught = false;
    bool invalid_length_caught = false;
    bool invalid_packet_id_caught = false;
    bool invalid_probability_caught = false;
    bool invalid_hotspot_caught = false;

    try
    {
        uniform1.select_destination(9);
    }
    catch (const std::invalid_argument&)
    {
        invalid_source_caught = true;
    }

    try
    {
        packet_generator.generate_packet(0, 50, 1);
    }
    catch (const std::invalid_argument&)
    {
        invalid_length_caught = true;
    }

    try
    {
        packet_generator.generate_packet(0, 65536, 4);
    }
    catch (const std::invalid_argument&)
    {
        invalid_packet_id_caught = true;
    }

    try
    {
        probability_generator.should_inject(1.5);
    }
    catch (const std::invalid_argument&)
    {
        invalid_probability_caught = true;
    }

    try
    {
        hotspot.set_hotspot(9);
    }
    catch (const std::invalid_argument&)
    {
        invalid_hotspot_caught = true;
    }

    check(invalid_source_caught,
          "Invalid source ID rejected");

    check(invalid_length_caught,
          "Invalid packet length rejected");

    check(invalid_packet_id_caught,
          "Invalid packet ID rejected");

    check(invalid_probability_caught,
          "Invalid injection probability rejected");

    check(invalid_hotspot_caught,
          "Invalid hotspot ID rejected");

    // Final result
    std::cout << "\n====================================\n";
    std::cout << "Total Passed: " << passed << "\n";
    std::cout << "Total Failed: " << failed << "\n";

    if (failed == 0)
    {
        std::cout << "TRAFFIC GENERATOR TEST: PASS\n";
    }
    else
    {
        std::cout << "TRAFFIC GENERATOR TEST: FAIL\n";
    }

    std::cout << "====================================\n";

    return (failed == 0) ? 0 : 1;
}

} // namespace case_traffic_generator_test

std::vector<suite::Case> verification_cases() { return {
{"arbiter_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_arbiter_test::entry(); }},
{"credit_cycle_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_credit_cycle_test::entry(); }},
{"credit_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_credit_test::entry(); }},
{"crossbar_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_crossbar_test::entry(); }},
{"deterministic_routing_demo", [](int argc,char** argv){ (void)argc; (void)argv; return case_deterministic_routing_demo::entry(argc,argv); }},
{"fifo_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_fifo_test::entry(); }},
{"flit_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_flit_test::entry(); }},
{"processing_element_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_processing_element_test::entry(argc,argv); }},
{"reservation_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_reservation_test::entry(); }},
{"router_adaptive_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_router_adaptive_test::entry(); }},
{"router_fifo_replacement_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_router_fifo_replacement_test::entry(); }},
{"router_reservation_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_router_reservation_test::entry(); }},
{"router_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_router_test::entry(); }},
{"routing_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_routing_test::entry(); }},
{"systemc_backpressure_smoke", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_backpressure_smoke::entry(argc,argv); }},
{"systemc_fifo_smoke", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_fifo_smoke::entry(argc,argv); }},
{"systemc_mesh_smoke", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_mesh_smoke::entry(argc,argv); }},
{"systemc_mesh_waveform_demo", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_mesh_waveform_demo::entry(argc,argv); }},
{"systemc_multi_packet_smoke", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_multi_packet_smoke::entry(argc,argv); }},
{"systemc_noc_smoke", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_noc_smoke::entry(argc,argv); }},
{"systemc_noc_traffic_sweep", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_noc_traffic_sweep::entry(argc,argv); }},
{"systemc_noc_traffic_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_noc_traffic_test::entry(argc,argv); }},
{"systemc_noc_uniform_random_latency", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_noc_uniform_random_latency::entry(argc,argv); }},
{"systemc_noc_uniform_random_latency_010", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_noc_uniform_random_latency_010::entry(argc,argv); }},
{"systemc_noc_west_first_hotspot_latency", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_noc_west_first_hotspot_latency::entry(argc,argv); }},
{"systemc_noc_west_first_hotspot_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_noc_west_first_hotspot_test::entry(argc,argv); }},
{"systemc_noc_west_first_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_noc_west_first_test::entry(argc,argv); }},
{"systemc_noc_west_first_transpose_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_noc_west_first_transpose_test::entry(argc,argv); }},
{"systemc_noc_xy_hotspot_baseline", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_noc_xy_hotspot_baseline::entry(argc,argv); }},
{"systemc_noc_xy_hotspot_latency", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_noc_xy_hotspot_latency::entry(argc,argv); }},
{"systemc_router_smoke", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_router_smoke::entry(argc,argv); }},
{"systemc_router_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_router_test::entry(argc,argv); }},
{"systemc_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_test::entry(argc,argv); }},
{"systemc_traffic_generator_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_traffic_generator_test::entry(argc,argv); }},
{"systemc_two_router_smoke", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_two_router_smoke::entry(argc,argv); }},
{"systemc_waveform_demo", [](int argc,char** argv){ (void)argc; (void)argv; return case_systemc_waveform_demo::entry(argc,argv); }},
{"traffic_generator_test", [](int argc,char** argv){ (void)argc; (void)argv; return case_traffic_generator_test::entry(); }}
}; }

int sc_main(int argc,char** argv) {
    try {
        suite::prepare_directories();
        const auto cases=verification_cases();
        if (argc>=3 && std::string(argv[1])=="--case")
            return suite::dispatch(cases,argv[2],argc-2,argv+2);
        if (argc==2 && std::string(argv[1])=="--list") {
            for (const auto& item:cases) std::cout << item.name << '\n';
            return 0;
        }
        if (argc==2 && std::string(argv[1])=="--quick") {
            const auto self=suite::executable_path();
            const std::vector<std::string> selected={
                "flit_test","fifo_test","routing_test","arbiter_test","crossbar_test",
                "reservation_test","credit_cycle_test","router_test","router_reservation_test",
                "router_adaptive_test","router_fifo_replacement_test","processing_element_test",
                "systemc_backpressure_smoke","systemc_multi_packet_smoke","systemc_mesh_smoke"};
            std::vector<suite::Outcome> outcomes;
            for (const auto& name:selected)
                outcomes.push_back(suite::run({name,self,{"--case",name}}));
            for (const std::string mode:{"xy","west_first"})
                outcomes.push_back(suite::run({"deterministic_"+mode+"_R6_R4",self,
                    {"--case","deterministic_routing_demo",mode,"6","4"}}));
            return suite::summarize(outcomes,"quick_summary.csv");
        }
        if (argc!=2 || std::string(argv[1])!="--all") {
            std::cout << "Usage: noc_verification_tb --quick | --all | --list | --case NAME [original arguments]\n";
            return argc==1?0:2;
        }
        std::cout << "3x3 MESH NoC - CONSOLIDATED VERIFICATION\n"
                  << "Each independent simulation runs in a fresh process.\n\n";
        std::vector<suite::Job> jobs;
        const auto self=suite::executable_path();
        auto add=[&](std::string label,std::string name,std::vector<std::string> extra={}) {
            std::vector<std::string> args{"--case",name};
            args.insert(args.end(),extra.begin(),extra.end());
            jobs.push_back({label,self,args});
        };
        for (const auto& item:cases) {
            if (item.name=="deterministic_routing_demo" ||
                item.name=="systemc_noc_traffic_sweep" ||
                item.name=="systemc_noc_uniform_random_latency" ||
                item.name=="systemc_noc_uniform_random_latency_010") continue;
            add(item.name,item.name);
        }
        for (const std::string mode:{"xy","west_first"}) {
            for (const auto& pair:std::vector<std::pair<std::string,std::string>>{{"6","4"},{"0","8"},{"8","0"},{"4","4"}})
                add("deterministic_"+mode+"_R"+pair.first+"_R"+pair.second,
                    "deterministic_routing_demo",{mode,pair.first,pair.second});
            for (const std::string name:{"systemc_noc_uniform_random_latency","systemc_noc_uniform_random_latency_010"})
                add(name+"_"+mode,name,{mode});
            for (const std::string probability:{"0.10","0.20","0.30"}) {
                std::string label=probability=="0.10"?"010":probability=="0.20"?"020":"030";
                add("uniform_"+label+"_"+mode,"systemc_noc_traffic_sweep",{mode,"uniform",probability,"101"});
            }
            for (const std::string pattern:{"transpose","hotspot"})
                add(pattern+"_"+mode,"systemc_noc_traffic_sweep",{mode,pattern,"0.05","101","4"});
        }
        jobs.push_back({"fixed_manifest_comparison",self.parent_path()/"noc_manifest_tb.exe",{"--compare"}});
        jobs.push_back({"six_combination_study",self.parent_path()/"noc_manifest_tb.exe",{"--study"}});
        std::vector<suite::Outcome> results;
        for (const auto& job:jobs) results.push_back(suite::run(job));
        return suite::summarize(results,"verification_summary.csv");
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n'; return 1;
    }
}
