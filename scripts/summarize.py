#!/usr/bin/env python3
"""汇总 results/summary.jsonl 与逐请求 CSV，生成 results/summary.md。
额外计算各服务自身耗时（cost_a-cost_b / cost_b-cost_c / cost_c）的均值与 P99，
用于与 DeepFlow 观测结果交叉验证。"""
import csv
import json
import os
from collections import defaultdict

ROOT = os.path.join(os.path.dirname(__file__), "..")
RES = os.path.join(ROOT, "results")


def pct(vals, p):
    if not vals:
        return 0.0
    s = sorted(vals)
    return float(s[min(len(s) - 1, int(p * (len(s) - 1) + 0.5))])


def main():
    summaries = []
    with open(os.path.join(RES, "summary.jsonl")) as f:
        for line in f:
            line = line.strip()
            if line:
                summaries.append(json.loads(line))

    lines = ["# 测试结果汇总（客户端视角）", "",
             "| 用例 | 请求数 | 错误 | payload | 平均(us) | P50 | P90 | P99 | Max |",
             "|---|---|---|---|---|---|---|---|---|"]
    for s in summaries:
        payload = "mixed" if s.get("mixed") else f"{s['payload_bytes']}B"
        lines.append(f"| {s['case']} | {s['count']} | {s['errors']} | {payload} | "
                     f"{s['avg_us']:.0f} | {s['p50_us']:.0f} | {s['p90_us']:.0f} | "
                     f"{s['p99_us']:.0f} | {s['max_us']:.0f} |")

    lines += ["", "## 各服务自身耗时（由响应内 cost 字段推算，单位 us）", "",
              "| 用例 | A_self 均值 | A_self P99 | B_self 均值 | B_self P99 | C_self 均值 | C_self P99 |",
              "|---|---|---|---|---|---|---|"]
    for s in summaries:
        path = os.path.join(RES, f"{s['case']}.csv")
        if not os.path.exists(path):
            continue
        selfs = defaultdict(list)
        with open(path) as f:
            for row in csv.DictReader(f):
                if row["status"] != "ok":
                    continue
                a, b, c = int(row["cost_us_a"]), int(row["cost_us_b"]), int(row["cost_us_c"])
                selfs["a"].append(max(0, a - b))
                selfs["b"].append(max(0, b - c))
                selfs["c"].append(c)
        if not selfs["a"]:
            continue
        avg = lambda v: sum(v) / len(v)  # noqa: E731
        lines.append(f"| {s['case']} | {avg(selfs['a']):.0f} | {pct(selfs['a'], .99):.0f} | "
                     f"{avg(selfs['b']):.0f} | {pct(selfs['b'], .99):.0f} | "
                     f"{avg(selfs['c']):.0f} | {pct(selfs['c'], .99):.0f} |")

    out = os.path.join(RES, "summary.md")
    with open(out, "w") as f:
        f.write("\n".join(lines) + "\n")
    print(f"written: {out}")


if __name__ == "__main__":
    main()