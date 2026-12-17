// Controlled manifest suite. Original experiment logic retained.

#include <systemc>
#include <iostream>
#include <cstdint>
#include <array>
#include <algorithm>
#include <cmath>
#include <vector>
#include <numeric>
#include <string>
#include <limits>
#include <stdexcept>

#include "systemc_noc_traffic_manifest.h"
#include "traffic_manifest.h"
#include "packet_scoreboard_manifest.h"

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

#define NOC_MANIFEST 1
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

// Experimental design: 3 patterns x 5 probabilities x 5 seeds x 2 modes.
// Each pair replays an independently constructed identical offered manifest.
int run_study(bool extended=true,std::string probability="0.10",std::string selected_seed="101",std::string cycles="2000") {
    using namespace suite;
    fs::create_directories("results/analysis/manifests");
    std::ofstream csv(extended?"results/analysis/traffic_study_runs.csv":"results/analysis/single_runs.csv");
    if (!csv) throw std::runtime_error("Cannot create study CSV");
    csv << "traffic_pattern,injection_probability,seed,generation_cycles,routing_mode,manifest_hash,packets,flits,average_latency_cycles,p95_latency_cycles,drain_cycles,manifest_backpressure_events,local_packets,mean_minimal_hops,log\n";
    std::vector<Outcome> outcomes;
    for (const std::string pattern:{"uniform","hotspot","transpose"}) {
        for (const std::string p : extended?std::vector<std::string>{"0.02","0.05","0.10","0.20","0.30"}:std::vector<std::string>{probability}) {
            for (const std::string seed : extended?std::vector<std::string>{"101","202","303","404","505"}:std::vector<std::string>{selected_seed}) {
                std::string previous_hash,previous_packets,previous_flits;
                for (const std::string mode:{"xy","west_first"}) {
                    std::string code=std::to_string(static_cast<int>(std::stod(p)*1000));
                    const std::string label=(extended?"study_":"single_")+pattern+"_p"+code+"_s"+seed+"_"+mode;
                    auto outcome=run({label,executable_path(),{mode,pattern,p,seed,"4",cycles}});
                    outcomes.push_back(outcome);
                    if (!outcome.passed) continue;
                    const std::string text=read_text(outcome.log);
                    auto get=[&](std::string expression) { return metric(text,expression); };
                    const std::string hash=get("Manifest FNV-1a hash: (0x[0-9a-fA-F]+)");
                    const std::string packets=get("Manifest packets: ([0-9]+)");
                    const std::string flits=get("Manifest flits: ([0-9]+)");
                    if (mode=="xy") {
                        previous_hash=hash;previous_packets=packets;previous_flits=flits;
                        fs::copy_file("traffic_manifest.csv",fs::path("results/analysis/manifests")/
                            (pattern+"_p"+code+"_s"+seed+".csv"),fs::copy_options::overwrite_existing);
                    } else if (hash!=previous_hash || packets!=previous_packets || flits!=previous_flits) {
                        throw std::runtime_error("Study pair has different offered workloads: "+label);
                    }
                    csv << pattern << ',' << p << ',' << seed << ',' << cycles << ','
                        << (mode=="xy"?"XY":"West-First") << ',' << hash << ',' << packets << ',' << flits << ','
                        << get("Average latency: ([0-9.]+) cycles") << ','
                        << get("95th percentile latency \\(P95\\): ([0-9.]+) cycles") << ','
                        << get("Drain cycles: ([0-9]+)") << ','
                        << get("Manifest FIFO-forward backpressure events: ([0-9]+)") << ','
                        << get("Manifest local packets: ([0-9]+)") << ','
                        << get("Mean minimal hops: ([0-9.]+)") << ',' << outcome.log.generic_string() << '\n';
                    csv.flush();
                }
            }
        }
    }
    return summarize(outcomes,extended?"study_summary.csv":"single_analysis_summary.csv");
}

int sc_main(int argc,char** argv) {
    try {
        suite::prepare_directories();
        if (argc==2 && std::string(argv[1])=="--study") return run_study();
        if (argc>=2 && std::string(argv[1])=="--single") {
            if (argc!=2 && argc!=5) throw std::invalid_argument("Usage: --single [probability seed cycles]");
            if (argc==5) {
                std::vector<std::string> validation={"traffic","xy","uniform",argv[2],argv[3],"4",argv[4]};
                std::vector<char*> pointers;
                for(auto& value:validation) pointers.push_back(value.data());
                (void)traffic::parse(int(pointers.size()),pointers.data());
            }
            return run_study(false,argc==5?argv[2]:"0.10",argc==5?argv[3]:"101",argc==5?argv[4]:"2000");
        }
        if (argc>=2 && std::string(argv[1])!="--compare")
            return traffic::entry(argc,argv);
        if (argc!=2) {
            std::cout << "Usage: noc_manifest_tb --compare | --study\n"
                      << "   or: noc_manifest_tb xy|west_first uniform|transpose|hotspot probability seed [hotspot]\n";
            return argc==1?0:2;
        }
        std::vector<suite::Outcome> outcomes;
        for (const std::string mode:{"xy","west_first"})
            outcomes.push_back(suite::run({"fixed_manifest_"+mode+"_020",suite::executable_path(),{mode,"uniform","0.20","101"}}));
        int status=suite::summarize(outcomes,"manifest_summary.csv");
        if (status) return status;
        std::ofstream csv("results/graphs/fixed_manifest_comparison.csv");
        if (!csv) throw std::runtime_error("Cannot create comparison CSV");
        csv << "routing_mode,manifest_hash,packets,flits,average_latency_cycles,p95_latency_cycles,drain_cycles,manifest_backpressure_events\n";
        std::cout << "\nCONTROLLED COMPARISON: uniform p=0.20 seed=101\n";
        std::cout << "Mode          Packets  Flits  Average   P95   Drain  Backpressure\n";
        std::string previous_hash,previous_packets,previous_flits;
        for (unsigned i=0;i<outcomes.size();++i) {
            const std::string text=suite::read_text(outcomes[i].log);
            auto get=[&](std::string pattern) { return suite::metric(text,pattern); };
            const std::string hash=get("Manifest FNV-1a hash: (0x[0-9a-fA-F]+)");
            const std::string packets=get("Manifest packets: ([0-9]+)");
            const std::string flits=get("Manifest flits: ([0-9]+)");
            const std::string avg=get("Average latency: ([0-9.]+) cycles");
            const std::string p95=get("95th percentile latency \\(P95\\): ([0-9.]+) cycles");
            const std::string drain=get("Drain cycles: ([0-9]+)");
            const std::string pressure=get("Manifest FIFO-forward backpressure events: ([0-9]+)");
            if (i && (hash!=previous_hash || packets!=previous_packets || flits!=previous_flits))
                throw std::runtime_error("Manifest workload mismatch between modes");
            previous_hash=hash; previous_packets=packets; previous_flits=flits;
            const std::string mode=i?"West-First":"XY";
            csv << mode << ',' << hash << ',' << packets << ',' << flits << ',' << avg << ',' << p95 << ',' << drain << ',' << pressure << '\n';
            std::cout << std::left << std::setw(14) << mode << std::setw(9) << packets
                      << std::setw(7) << flits << std::setw(10) << avg << std::setw(6)
                      << p95 << std::setw(7) << drain << pressure << '\n';
        }
        std::cout << "Manifest hash: " << previous_hash << '\n';
        std::cout << "CSV: results/graphs/fixed_manifest_comparison.csv\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n'; return 1;
    }
}
