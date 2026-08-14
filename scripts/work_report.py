#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
工作日报/周报自动生成脚本
脚本收集数据 → AI生成精简报告 → 发钉钉单聊
用法:
  python3 work_report.py daily          # 生成日报并发送
  python3 work_report.py weekly         # 生成周报并发送
  python3 work_report.py daily --dry-run  # 只生成不发送
"""

import json
import subprocess
import sys
import os
import re
from datetime import datetime, timedelta

DWS = os.path.expanduser("~/.local/bin/dws")
YUQUE = os.path.expanduser("~/.local/bin/yuque")
CFUSE = os.path.expanduser("~/.local/bin/cfuse")
USER_ID = "439895"
TMP_DIR = "/tmp/work_report"

FILTER_GROUP_KEYWORDS = ["Homi", "数字员工茶水间", "街舞"]
FILTER_SENDERS = ["smile告警机器人", "研发小蜜(蚂蚁钉)", "埋点查询(蚂蚁钉)", "Dima Project"]
FILTER_CONTENT_KEYWORDS = ["SLS告警"]


def run_cmd(cmd, timeout=30):
    try:
        result = subprocess.run(cmd, shell=True, capture_output=True, text=True, timeout=timeout)
        if result.returncode != 0:
            return None, result.stderr
        try:
            return json.loads(result.stdout), None
        except json.JSONDecodeError:
            return None, f"JSON parse error: {result.stdout[:200]}"
    except subprocess.TimeoutExpired:
        return None, "Command timeout"
    except Exception as e:
        return None, str(e)


def get_dates(mode="daily"):
    now = datetime.now()
    today_18 = now.replace(hour=18, minute=0, second=0, microsecond=0)
    if mode == "daily":
        end = today_18
        start = end - timedelta(days=1)
        if now.weekday() == 0:
            start = end - timedelta(days=3)
        report_date = now.strftime("%Y-%m-%d")
    else:
        days_since_friday = (now.weekday() - 4) % 7
        this_friday = now - timedelta(days=days_since_friday)
        this_friday_noon = this_friday.replace(hour=12, minute=0, second=0, microsecond=0)
        last_friday_noon = this_friday_noon - timedelta(days=7)
        start = last_friday_noon
        end = this_friday_noon
        report_date = f"{last_friday_noon.strftime('%m/%d')}~{this_friday_noon.strftime('%m/%d')}"
    return start, end, report_date


def fetch_dingtalk(start, end):
    start_str = start.strftime("%Y-%m-%d %H:%M:%S")
    end_str = end.strftime("%Y-%m-%d %H:%M:%S")
    all_msgs = []
    cursor = "0"
    has_more = True
    while has_more:
        cmd = f'{DWS} chat message list-all --start "{start_str}" --end "{end_str}" --limit 50 --cursor "{cursor}" --format json'
        data, _ = run_cmd(cmd, 30)
        if not data or not data.get("success"):
            break
        result = data.get("result", {})
        for conv in result.get("conversationMessagesList", []):
            title = conv.get("title", "")
            is_single = conv.get("singleChat", False)
            if not is_single and any(kw in title for kw in FILTER_GROUP_KEYWORDS):
                continue
            for msg in conv.get("messages", []):
                sender = msg.get("sender", "")
                content = msg.get("content", "")
                if any(fs in sender for fs in FILTER_SENDERS):
                    continue
                if any(fc in content for fc in FILTER_CONTENT_KEYWORDS):
                    continue
                if content.strip().startswith("[图片消息]") and len(content) < 200:
                    continue
                all_msgs.append({"title": title, "sender": sender, "content": content[:300], "time": msg.get("createTime", ""), "is_single": is_single})
        has_more = result.get("hasMore", False)
        cursor = result.get("nextCursor", "")
        if not cursor:
            break
    return all_msgs


def fetch_minutes(start, end):
    start_str = start.strftime("%Y-%m-%dT%H:%M:%S+08:00")
    end_str = end.strftime("%Y-%m-%dT%H:%M:%S+08:00")
    cmd = f'{DWS} minutes list all --start "{start_str}" --end "{end_str}" --format json'
    data, _ = run_cmd(cmd, 30)
    if not data or not data.get("success"):
        return []
    items = data.get("result", {}).get("itemList", [])
    meetings = []
    for item in items:
        uuid = item.get("uuid", "")
        title = item.get("title", "")
        keywords = item.get("keywordsInfo", {}).get("keywords", [])
        summary = ""
        if uuid:
            s_data, _ = run_cmd(f'{DWS} minutes get summary --id "{uuid}" --format json', 30)
            if s_data and s_data.get("success"):
                summary = s_data.get("result", {}).get("fullSummary", "")[:2000]
        todos = []
        t_data, _ = run_cmd(f'{DWS} minutes get todos --id "{uuid}" --format json', 30)
        if t_data and t_data.get("success"):
            for a in t_data.get("result", {}).get("actions", []):
                if isinstance(a, str):
                    todos.append(a)
                elif isinstance(a, dict):
                    todos.append(a.get("value", ""))
        meetings.append({"title": title, "keywords": keywords, "summary": summary, "todos": todos})
    return meetings


def fetch_calendar(start, end):
    start_str = start.strftime("%Y-%m-%dT00:00:00+08:00")
    end_str = end.strftime("%Y-%m-%dT23:59:59+08:00")
    cmd = f'{DWS} calendar event list --start "{start_str}" --end "{end_str}" --format json'
    data, _ = run_cmd(cmd, 30)
    if not data:
        return []
    events = data.get("result", {}).get("events", [])
    return [{"title": e.get("summary", ""), "start": e.get("start", {}).get("dateTime", ""), "end": e.get("end", {}).get("dateTime", ""), "attendees": [a.get("displayName", "") for a in e.get("attendees", [])]} for e in events]


def fetch_yuque():
    data, _ = run_cmd(f'{YUQUE} list recent --type doc --limit 10 --json', 30)
    if not data:
        return []
    docs = []
    for item in data if isinstance(data, list) else []:
        docs.append({"title": item.get("title", ""), "action": item.get("action", ""), "book": item.get("target", {}).get("book_name", "")})
    return docs


def fetch_oa(start, end):
    start_str = start.strftime("%Y-%m-%dT00:00:00+08:00")
    end_str = end.strftime("%Y-%m-%dT23:59:59+08:00")
    cmd = f'{DWS} oa approval list-pending --start "{start_str}" --end "{end_str}" --format json'
    data, _ = run_cmd(cmd, 30)
    if not data:
        return []
    return data.get("result", data).get("processInstanceList", [])


def build_data_text(report_date, mode, messages, meetings, calendar, yuque_docs, approvals):
    """把所有数据拼成结构化文本，供AI生成报告"""
    text = f"报告日期: {report_date}\n报告类型: {'日报' if mode == 'daily' else '周报'}\n\n"

    # 钉钉消息按会话分组
    convs = {}
    for msg in messages:
        key = msg["title"] if not msg["is_single"] else f"单聊-{msg['title']}"
        convs.setdefault(key, []).append(msg)
    sorted_convs = sorted(convs.items(), key=lambda x: len(x[1]), reverse=True)

    text += "=== 钉钉对话记录（已过滤Homi群/街舞群/告警机器人）===\n"
    for conv_name, msgs in sorted_convs:
        text += f"\n【{conv_name}】({len(msgs)}条)\n"
        for m in sorted(msgs, key=lambda x: x["time"]):
            content = re.sub(r'@[\w\u4e00-\u9fff]+\([^)]+\)\s*', '', m["content"])
            content = re.sub(r'\[图片消息\]\(.*?\)', '[图片]', content)
            text += f"  {m['time'][11:16]} {m['sender']}: {content[:200]}\n"

    # 会议
    text += "\n=== 日历会议 ===\n"
    for e in calendar:
        s = e["start"][11:16] if len(e["start"]) > 16 else ""
        en = e["end"][11:16] if len(e["end"]) > 16 else ""
        text += f"  {s}-{en} {e['title']} | 参会: {', '.join(e['attendees'][:5])}\n"

    # 会议闪记摘要
    if meetings:
        text += "\n=== 会议闪记摘要 ===\n"
        for m in meetings:
            text += f"\n【{m['title']}】\n"
            clean_summary = re.sub(r'<[^>]+>', '', m["summary"][:800])
            text += f"  摘要: {clean_summary}\n"
            if m["todos"]:
                text += f"  待办: {'; '.join(m['todos'][:3])}\n"

    # 语雀
    if yuque_docs:
        text += "\n=== 语雀文档 ===\n"
        for d in yuque_docs:
            text += f"  {d['title']} ({d['book']}) - {d['action']}\n"

    # 审批
    if approvals:
        text += f"\n=== OA审批 ({len(approvals)}条) ===\n"

    return text


def ai_generate_report(data_text, mode):
    """调用 cfuse exec 让AI生成精简报告"""
    report_type = "日报" if mode == "daily" else "周报"

    prompt = f"""你是一个工作{report_type}助手。以下是从多个数据源收集到的原始工作数据，请生成一份精简的{report_type}。

要求：
1. 按议题收敛，不逐条罗列消息，提炼出关键结论和决策
2. 每个议题提取"韩璐（花名鹿睫Miah）的行动项"
3. 优先级分级：🔴重点/未决 > 🟡需跟进 > 🟢已完成
4. 不需要行动的动态压缩为一行
5. 明确列出风险与阻塞
6. 总篇幅控制在800字以内（周报1200字以内）
7. 直接输出Markdown格式，不要加代码块

模板：
# {'📋 每日工作总结' if mode == 'daily' else '📊 每周工作总结'} | {{日期}}

## 一、今日重点（周报为"本周重点"）
### 🔴 {{议题}}
{{1-2句话讲清发生了什么+结论}}
**你的行动项：** {{韩璐需要做的事}}
（🟡🟢同理）

## 二、其他动态
- {{议题}}：{{一句话}}

## 三、明日待办（周报为"下周计划"）
1. {{事项}}

## 四、风险与阻塞
- {{风险点}}

---
> AI自动汇总

以下是原始数据：

{data_text}
"""

    # 写入临时文件
    os.makedirs(TMP_DIR, exist_ok=True)
    prompt_file = f"{TMP_DIR}/prompt.txt"
    with open(prompt_file, "w") as f:
        f.write(prompt)

    # 调用 cfuse exec
    cmd = f'{CFUSE} exec --skip-git-repo-check < {prompt_file}'
    result = subprocess.run(cmd, shell=True, capture_output=True, text=True, timeout=120)
    report = result.stdout.strip()

    # 清理：去掉代码块包裹、终端控制字符
    report = re.sub(r'^```\w*\n', '', report)
    report = re.sub(r'\n```$', '', report)
    report = re.sub(r'\x1b\[[?]?[0-9;]*[a-zA-Z]', '', report)  # ANSI控制字符
    report = re.sub(r'\[?25[hl]', '', report)  # 光标控制

    return report.strip()


def send_message(content):
    tmp_file = f"{TMP_DIR}/msg.txt"
    os.makedirs(TMP_DIR, exist_ok=True)
    with open(tmp_file, "w") as f:
        f.write(content)
    cmd = f'{DWS} chat message send --user "{USER_ID}" --text "$(cat {tmp_file})" --format json'
    data, err = run_cmd(cmd, 30)
    if data and data.get("success"):
        print("✅ 已发送到钉钉单聊")
        return True
    else:
        print(f"❌ 发送失败: {err}")
        return False


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "daily"
    dry_run = "--dry-run" in sys.argv
    os.makedirs(TMP_DIR, exist_ok=True)

    print(f"=== {'日报' if mode == 'daily' else '周报'} ===")
    start, end, report_date = get_dates(mode)
    print(f"时间: {start.strftime('%m-%d %H:%M')} ~ {end.strftime('%m-%d %H:%M')}")

    print("📱 钉钉消息...")
    messages = fetch_dingtalk(start, end)
    print(f"   {len(messages)}条")

    print("📅 日历...")
    calendar = fetch_calendar(start, end)
    print(f"   {len(calendar)}场会议")

    print("🎙 闪记...")
    meetings = fetch_minutes(start, end)
    print(f"   {len(meetings)}篇")

    print("📝 语雀...")
    yuque_docs = fetch_yuque()
    print(f"   {len(yuque_docs)}篇")

    print("📋 OA审批...")
    approvals = fetch_oa(start, end)
    print(f"   {len(approvals)}条")

    print("🤖 AI生成报告...")
    data_text = build_data_text(report_date, mode, messages, meetings, calendar, yuque_docs, approvals)
    report = ai_generate_report(data_text, mode)
    print(f"   报告长度: {len(report)}字符")

    if dry_run:
        print("\n--- 报告内容 ---\n")
        print(report)
        print("\n--- 结束 ---")
        return

    print("📤 发送...")
    send_message(report)


if __name__ == "__main__":
    main()