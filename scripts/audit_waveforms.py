"""Read existing waveform outputs, check timing/semantics, write an audit report."""
from pathlib import Path
import csv
import hashlib
import json
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]
WAVES = ROOT / 'results/waveforms'
OUT = ROOT / 'results/waveform_audit'
OUT.mkdir(exist_ok=True)


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def parse(path):
    text = path.read_text()
    scale = re.search(r'\$timescale\s+(\d+)\s*(fs|ps|ns|us|ms|s)\s+\$end', text)
    require(scale, 'Missing timescale: ' + path.name)
    factor = int(scale[1]) * dict(fs=1e-6, ps=.001, ns=1, us=1000, ms=1000000, s=1000000000)[scale[2]]
    scope, declarations, traces, ids = [], {}, {}, {}
    header, body = re.split(r'\$enddefinitions\s+\$end', text, maxsplit=1)
    for block in re.findall(r'\$(scope|upscope|var)\s+(.*?)\$end', header, re.S):
        kind, contents = block
        fields = contents.split()
        if kind == 'scope':
            scope.append(fields[1])
        elif kind == 'upscope':
            scope.pop()
        else:
            variable_type, width, ident, name = fields[:4]
            full = '.'.join(scope + [name])
            require(full not in declarations, 'Duplicate declaration: ' + full)
            declarations[full] = (variable_type, int(width))
            ids.setdefault(ident, []).append(full)
            traces[full] = []
    require(not scope, 'Unclosed scope: ' + path.name)
    time = 0
    # Remove comment/dump directive text, keeping value lines inside dumpvars.
    body = re.sub(r'\$comment.*?\$end', '', body, flags=re.S)
    for line in body.splitlines():
        line = line.strip()
        if not line or line.startswith('$'):
            continue
        if line.startswith('#'):
            new_time = int(line[1:]) * factor
            require(new_time >= time, 'Time went backwards: ' + path.name)
            time = new_time
            continue
        if line[0] in 'bsr':
            raw, ident = line[1:].split()
            value = raw if line[0] == 's' else (None if re.search('[xz]', raw, re.I) else int(raw, 2))
        else:
            raw, ident = line[0], line[1:]
            require(raw in '01xzXZ', 'Invalid VCD value: ' + line)
            value = None if raw.lower() in 'xz' else int(raw)
        require(ident in ids, 'Undefined VCD identifier: ' + ident)
        for name in ids[ident]:
            kind, width = declarations[name]
            if kind != 'string' and value is not None:
                require(0 <= value < 2**width, 'Value exceeds signal width: ' + name)
            traces[name].append((time, value))
    require(all(traces.values()), 'Signal never initialized: ' + path.name)
    return declarations, traces, time


def value_at(trace, time):
    values = [v for t, v in trace if t <= time]
    return values[-1] if values else None


def compact(trace):
    result = []
    for point in trace:
        if not result or result[-1][1] != point[1]:
            result.append(point)
    return result


def highs(trace):
    return [t for t, v in compact(trace) if v == 1]


def check_equal(actual, expected, message):
    require(actual == expected, '{}: {} != {}'.format(message, actual, expected))


def main():
    files = sorted(WAVES.glob('*.vcd'))
    parsed = {p.name: parse(p) for p in files}
    for item in json.loads((ROOT / 'reference/waveform_sha256.json').read_text()):
        content = (WAVES / item['file']).read_text().replace('\r\n', '\n')
        content = re.sub(r'\$date.*?\$end', '', content, flags=re.S).strip()
        check_equal(hashlib.sha256(content.encode()).hexdigest(), item['sha256'], 'Original fingerprint ' + item['file'])
    # Independently check the original model experiment, not only its hashes.
    old = parsed['congestion_routing.vcd'][1]
    check_equal(highs(old['SystemC.head_route_committed']), [170], 'Congestion HEAD commit')
    for name, expected in [('east_available_credits', 0), ('south_available_credits', 3),
                           ('selected_output', 3), ('adaptive_alternative_selected', 1),
                           ('east_candidate_legal', 1), ('south_candidate_legal', 1)]:
        check_equal(value_at(old['SystemC.' + name], 170), expected, name)
    check_equal(old['SystemC.east_available_credits'][-1][1], 4, 'Original EAST recovery')
    credits_old = parsed['credit_flow_control.vcd'][1]
    for time in range(20, 281, 10):
        check_equal(value_at(credits_old['SystemC.east_available_credits'], time) +
                    value_at(credits_old['SystemC.east_credits_consumed'], time), 4, 'Original credit accounting')
    packet_old = parsed['packet_transmission.vcd'][1]
    for t, valid in packet_old['SystemC.output_valid']:
        if valid == 1:
            expected = 3 if t == 170 else 2
            check_equal(value_at(packet_old['SystemC.output_port'], t), expected, 'Original output direction')
    mesh = parsed['mesh_packet_transmission.vcd'][1]
    for name, expected in [('pe6_transmitted_flits', 4), ('pe4_received_flits', 4),
                           ('committed_head_decisions', 3), ('r6_selected_output', 2),
                           ('r7_selected_output', 3), ('r4_selected_output', 0)]:
        check_equal(mesh['SystemC.' + name][-1][1], expected, 'Original mesh ' + name)
    for mode in ['xy', 'west_first']:
        measured = list(csv.DictReader((ROOT / ('results/analysis/packet_r6_r4_' + mode + '.csv')).open()))
        require(len(measured) == 20, 'Missing CSV events')
        transfer = parsed['packet_r6_r4_' + mode + '.vcd'][1]
        mechanisms = parsed['packet_r6_r4_' + mode + '_mechanisms.vcd'][1]
        for stage, name in enumerate(['pe6_inject', 'r6_to_r7', 'r7_to_r4', 'r4_to_pe4', 'pe4_deliver'], 1):
            expected = sorted((int(r['time_ns']), int(r['sequence'])) for r in measured if int(r['stage']) == stage)
            check_equal(highs(transfer['packet.' + name + '_transfer']), [t for t, _ in expected], 'Measured transfer ' + name)
            for time, seq in expected:
                check_equal(value_at(transfer['packet.' + name + '_sequence'], time), seq, 'Measured sequence ' + name)
        for router, input_port, output, head, direction, mask in [
            (6, 'LOCAL', 'EAST', 50, 2, 4 if mode == 'xy' else 12),
            (7, 'WEST', 'SOUTH', 80, 3, 8), (4, 'NORTH', 'LOCAL', 110, 0, 1)]:
            prefix = 'packet.r{}.'.format(router)
            clear = parsed['packet_clear_{}_r{}.vcd'.format(mode, router)][1]
            p = 'R{}.'.format(router)
            expected_core = [head + 10*i for i in range(4)]
            for signal in ['inferred_output_request', 'inferred_arbiter_grant', 'inferred_crossbar_transfer',
                           'inferred_spend_downstream_credit', 'inferred_return_upstream_credit_queued']:
                check_equal(highs(mechanisms[prefix + signal]), expected_core, signal)
            check_equal(compact(mechanisms[prefix + 'inferred_output_reserved']),
                        [(0, 0), (head, 1), (head+30, 0)], 'Reservation')
            check_equal(value_at(mechanisms[prefix + 'sampled_output_0L_1N_2E_3S_4W'], head+5), direction, 'Direction')
            check_equal(value_at(mechanisms[prefix + 'sampled_legal_mask_1L_2N_4E_8S_16W'], head+5), mask, 'Legal mask')
            credit_trace = mechanisms[prefix + 'sampled_' + output + '_credits']
            check_equal([v for _, v in compact(credit_trace) if v is not None], [4,3,2,1,0,1,2,3,4], 'Credit recovery')
            for short, full in [('HEAD_routing_i', 'inferred_HEAD_routing'), ('request_output_i', 'inferred_output_request'),
                                ('arbiter_grant_i', 'inferred_arbiter_grant'), ('crossbar_transfer_i', 'inferred_crossbar_transfer'),
                                ('output_reserved_i', 'inferred_output_reserved'), ('FIFO_used_s', 'sampled_' + input_port + '_FIFO_occupancy'),
                                ('credits_free_s', 'sampled_' + output + '_credits'), ('credit_back_s', 'sampled_returned_credit_available')]:
                check_equal(compact(clear[p + short]), compact(mechanisms[prefix + full]), 'Clear view ' + short)
            for seq, label in enumerate(['HEAD_0_stage', 'BODY_1_stage', 'BODY_2_stage', 'TAIL_3_stage']):
                core = head + 10*seq
                check_equal(compact(clear[p + label]), [(0, '-'), (core-10, 'FIFO'), (core, 'CORE*'),
                            (core+10, 'SENT'), (core+20, '-')], 'Flit stage ' + label)
    # Resolve every saved signal selection to a declaration in its actual VCD.
    layouts = sorted(WAVES.glob('*.gtkw'))
    for layout in layouts:
        stem = re.sub(r'_mechanisms_r[674]$', '_mechanisms', layout.stem)
        require(stem + '.vcd' in parsed, 'Layout has no waveform: ' + layout.name)
        declarations = parsed[stem + '.vcd'][0]
        for row in layout.read_text().splitlines():
            if row.startswith(('SystemC.', 'packet.', 'R6.', 'R7.', 'R4.')):
                signal = re.sub(r'\[\d+:0\]$', '', row)
                require(signal in declarations, 'Missing layout signal: ' + row)
    converter = Path('C:/msys64/ucrt64/bin/vcd2fst.exe')
    for path in files:
        result = subprocess.run([str(converter), str(path), str(OUT / (path.stem + '.fst'))], capture_output=True, text=True)
        require(result.returncode == 0, 'GTKWave VCD parser rejected: ' + path.name + result.stderr)
    for fst in WAVES.glob('*.fst'):
        restored = OUT / (fst.stem + '_roundtrip.vcd')
        result = subprocess.run(['C:/msys64/ucrt64/bin/fst2vcd.exe', '-f', str(fst), '-o', str(restored)], capture_output=True, text=True)
        require(result.returncode == 0, 'FST rejected: ' + fst.name)
        _, traces, _ = parse(restored)
        reference = parsed['packet_clear_xy_r6.vcd'][1]
        check_equal({k:compact(v) for k,v in traces.items()}, {k:compact(v) for k,v in reference.items()}, 'FST roundtrip')
    report = ['# Waveform audit', '',
              '**PASS: {} VCD files, {} saved layouts, and the existing FST preview.**'.format(len(files), len(layouts)), '',
              '| VCD | Signals | End time (ns) | Result |', '|---|---:|---:|---|']
    for path in files:
        declarations, _, end = parsed[path.name]
        report.append('| {} | {} | {:g} | PASS |'.format(path.name, len(declarations), end))
    report += ['', 'Checks: original five fingerprints; VCD syntax/width/time checks; GTKWave VCD-to-FST parsing for every VCD; layout signal paths; original mesh delivery counters; congestion decision; credit accounting; measured packet CSV events; all router reservations, legal candidates and credit histories; six simplified views; FST roundtrip.', '',
               '## Interpretation limits', '',
               '- This is a file/data audit, not a visual inspection of every GTKWave window or proof of all possible router workloads.',
               '- Inferred/internal educational signals are reconstructed from unchanged code, not direct internal probes. Request/grant/crossbar share a clock edge.',
               '- CORE* and SENT block widths are display annotations, not hardware execution or valid-pulse durations.',
               '- Sampled state is observed 5 ns after the core edge in the mesh packet experiments. Unknown x before first sample is expected.',
               '- The original east_credit_return_request remains high from 190 ns to trace end because the bench writes false/true in the same delta on successive requests and does not clear the final flag. Do not count its rising edges as the number of returned credits. Credit accounting/recovery itself passes.',
               '- The congestion trace checks one local West-First HEAD decision, not end-to-end delivery on a congested alternative path.',
               '- Matching XY/West-First clear views are expected for this uncongested packet. Their legal-candidate masks differ at R6 in the mechanism files.',
               '- Original mesh transmission/reception counters are sampled; their updates are not exact channel-transfer timestamps.',
               '- packet_clear_xy_r6_check.fst is a redundant parser-validation preview, not another experiment.', '']
    (ROOT / 'results/WAVEFORM_AUDIT.md').write_text('\n'.join(report))
    print(report[2])
    print('Report: results/WAVEFORM_AUDIT.md')


if __name__ == '__main__':
    main()
