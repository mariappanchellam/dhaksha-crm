#!/usr/bin/env python3
"""Makes one video per test case from the pictures of a screen-test run.

  crm_ui_test ... --frames frames/        (one picture per check and frames/frames.txt)
  python3 app/tests/make_videos.py frames/ videos/

Each video shows the screen after every checked step, with the step's text and result beside it.
The videos are a record of an automated run: nobody is typing; each picture is held for a few seconds.
Needs Pillow and ffmpeg. Also writes videos/test_cases.md, the list of test cases with their steps.
"""
import os, subprocess, sys, textwrap
from PIL import Image, ImageDraw, ImageFont

src, out = sys.argv[1], sys.argv[2]
HOLD = 2.5   # seconds per step
ROLES = {"admin": "Super admin", "crm": "Chennai CRM manager", "svc": "Chennai service manager", "inv": "Chennai inventory manager",
         "fin": "Chennai finance manager", "dealer": "Dealer admin", "tech": "Dealer technician", "acc": "Dealer accounts", "farmer": "Customer"}
WALK = [("walk: customer signs in again", "Customer sees the closed crash and no invoice or dealer prices"),
        ("walk: customer signs in", "Customer reports a crash"),
        ("walk: CRM manager signs in again", "Chennai approves the repair"),
        ("walk: CRM manager signs in", "Chennai acknowledges the crash and assigns a dealer"),
        ("walk: technician signs in again", "Technician repairs with a part, hands over, sends for QC"),
        ("walk: technician signs in", "Technician inspects the drone and sends the assessment"),
        ("walk: dealer accounts signs in", "Dealer accounts completes and submits the invoice"),
        ("walk: service manager signs in", "Service manager verifies the invoice; QC closes the crash"),
        ("walk: finance manager signs in", "Finance approves (one line rejected), pays every category, corrects a payment")]

steps = []
for line in open(os.path.join(src, "frames.txt"), encoding="utf-8"):
    name, result, what = line.rstrip("\n").split("|", 2)
    steps.append((name, result, what))

cases, current = [], None   # [title, [steps]]
for name, result, what in steps:
    title = None
    if what.startswith("walk: "):
        for marker, t in WALK:
            if what == marker:
                title = t
                break
    elif what.startswith("parts invoice:"):
        title = "Super admin raises the tax invoice for a dealer's parts request, records a payment; the dealer sees it"
    elif what.startswith("masters:"):
        title = "Administrator loads drones, customers, service partners and engineers from Excel"
    elif what.startswith("price list:"):
        title = "Inventory manager loads the Excel price list, approves it, and the dashboard shows it"
    elif what.startswith(("offline", "back online")):
        title = "Phone or desktop app without a connection: sign in, read, report a crash, send later"
    else:
        user = what.split(":")[0]
        title = "%s: sign in and open every screen of the role" % ROLES.get(user, user)
    if title and (current is None or current[0] != title) and not (what.startswith("walk: ") and title is None):
        current = [title, []]
        cases.append(current)
    current[1].append((name, result, what.split(": ", 1)[1] if ": " in what else what))

# order: the crash from report to payment first, then offline, then the roles
def rank(case):
    t = case[0]
    order = ["Customer reports", "Chennai acknowledges", "Technician inspects", "Chennai approves", "Technician repairs", "Dealer accounts completes",
             "Service manager verifies", "Finance approves", "Customer sees", "Super admin raises", "Inventory manager loads", "Administrator loads", "Phone or desktop app"]
    for i, start in enumerate(order):
        if t.startswith(start):
            return i
    return 100
cases = sorted(cases, key=rank)   # stable: the roles keep the order of the run

def font(size, bold=False):
    for f in (["DejaVuSans-Bold.ttf"] if bold else ["DejaVuSans.ttf"]):
        try:
            return ImageFont.truetype(f, size)
        except OSError:
            pass
    return ImageFont.load_default()

W, H = 1280, 960
os.makedirs(out, exist_ok=True)
listing = ["# Test cases of the recorded run", "", "Automated run of the application's screens against a demo server with made-up data.",
           "One video per test case; each step is checked by the test and shown with its result.", ""]
for number, (title, case_steps) in enumerate(cases, 1):
    code = "TC-%02d" % number
    work = os.path.join(out, "_" + code)
    os.makedirs(work, exist_ok=True)
    failed = [s for s in case_steps if s[1] != "ok"]
    for i, (name, result, what) in enumerate(case_steps):
        canvas = Image.new("RGB", (W, H), "#F4F1EA")
        shot = Image.open(os.path.join(src, name + ".png")).convert("RGB")
        scale = min((H - 40) / shot.height, 620 / shot.width)
        shot = shot.resize((int(shot.width * scale), int(shot.height * scale)), Image.LANCZOS)
        canvas.paste(shot, (20, (H - shot.height) // 2))
        d = ImageDraw.Draw(canvas)
        d.rectangle([20, (H - shot.height) // 2, 20 + shot.width, (H - shot.height) // 2 + shot.height], outline="#B8B2A4")
        x, y = 40 + shot.width + 20, 40
        d.text((x, y), code, font=font(30, True), fill="#1F6B52"); y += 46
        for l in textwrap.wrap(title, 34):
            d.text((x, y), l, font=font(24, True), fill="#17362B"); y += 32
        y += 14
        d.text((x, y), "Step %d of %d" % (i + 1, len(case_steps)), font=font(18), fill="#6B6B6B"); y += 34
        first = max(0, min(i - 6, len(case_steps) - 16))
        for j in range(first, min(len(case_steps), first + 16)):
            done, now = j < i, j == i
            mark = ("✓" if case_steps[j][1] == "ok" else "✗") if (done or now) else "·"
            colour = "#B3261E" if case_steps[j][1] != "ok" and (done or now) else ("#17362B" if now else ("#1F6B52" if done else "#9A9A9A"))
            lines = textwrap.wrap(case_steps[j][2], 44) or [""]
            if now:
                d.rectangle([x - 8, y - 4, W - 20, y + 26 * len(lines) + 2], fill="#DDEDE5")
            d.text((x, y), mark, font=font(18, True), fill=colour)
            for l in lines:
                d.text((x + 26, y), l, font=font(18, now), fill=colour); y += 26
            y += 6
        d.text((x, H - 40), "Automated run on demo data. Dhaksha CRM 1.0.1", font=font(14), fill="#8A8A8A")
        canvas.save(os.path.join(work, "%04d.png" % i))
    video = os.path.join(out, "%s.mp4" % code)
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-framerate", str(1 / HOLD), "-i", os.path.join(work, "%04d.png"),
                    "-vf", "fps=10,format=yuv420p", "-c:v", "libx264", "-crf", "26", "-movflags", "+faststart", video], check=True)
    for f in os.listdir(work):
        os.remove(os.path.join(work, f))
    os.rmdir(work)
    listing += ["## %s  %s" % (code, title), "", "Result: **%s** (%d steps). Video: `%s.mp4`" % ("FAILED" if failed else "passed", len(case_steps), code), ""]
    listing += ["%d. %s%s" % (k + 1, s[2], "" if s[1] == "ok" else "  **FAILED**") for k, s in enumerate(case_steps)] + [""]
    print(code, "FAILED" if failed else "passed", len(case_steps), "steps", title)
open(os.path.join(out, "test_cases.md"), "w", encoding="utf-8").write("\n".join(listing))
