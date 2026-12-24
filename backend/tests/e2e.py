#!/usr/bin/env python3
"""
End-to-end test of the Dhaksha CRM server against a real PostgreSQL.

It creates a fresh database, loads database/schema.sql, seed_roles.sql and api_role.sql,
starts the server, and walks one crash from report to full payment through the HTTP API,
checking dealer isolation, price visibility, stock rules, locked revisions and the SLA job.

    python3 backend/tests/e2e.py --server build/dhaksha_crm_server --keytool build/crm_keytool \
        [--pg-host 127.0.0.1 --pg-port 5432 --pg-admin postgres]

The PostgreSQL admin login is used only to create the test database and the test API role.
All test data is made up; no business data is read.
"""
import argparse
import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.request
import uuid

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ap = argparse.ArgumentParser()
ap.add_argument("--server", required=True)
ap.add_argument("--keytool", required=True)
ap.add_argument("--pg-host", default="127.0.0.1")
ap.add_argument("--pg-port", default="5432")
ap.add_argument("--pg-admin", default="postgres")
ap.add_argument("--port", default="18080")
ap.add_argument("--db", default="crm_e2e")
ap.add_argument("--server-log", default=os.devnull, help="file for the server's own output")
A = ap.parse_args()
BASE = f"http://127.0.0.1:{A.port}"
PASSWORD = "test-password-1234"   # test accounts only
SETUP_CODE = "e2e-setup-code"
checks = 0


def psql(db, *args, user=None, check=True):
    cmd = ["psql", "-h", A.pg_host, "-p", A.pg_port, "-U", user or A.pg_admin, "-d", db, "-v", "ON_ERROR_STOP=1", "-qAt", *args]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if check and r.returncode != 0:
        sys.exit(f"psql failed: {' '.join(cmd)}\n{r.stderr}")
    return r


def sql(statement, check=True):
    return psql(A.db, "-c", "SET search_path = crm, public; " + statement, check=check)


def call(method, path, token=None, body=None):
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(BASE + path, data=data, method=method)
    if token:
        req.add_header("Authorization", "Bearer " + token)
    if data is not None:
        req.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            return resp.status, json.loads(resp.read() or b"{}")
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read() or b"{}")


def ok(cond, what):
    global checks
    checks += 1
    if not cond:
        raise AssertionError(what)


def expect(status, result, what):
    ok(result[0] == status, f"{what}: expected HTTP {status}, got {result[0]} {result[1]}")
    return result[1]


def keytool(*args):
    env = dict(os.environ, CRM_KEYTOOL_PASSWORD=PASSWORD)
    return json.loads(subprocess.run([A.keytool, *args], capture_output=True, text=True, env=env, check=True).stdout)


def register(login, **fields):
    k = keytool("register", login)
    return call("POST", "/api/register", body=dict(login=login, fullName=login.title(), publicKey=k["publicKey"], proof=k["proof"], **fields))


def login(name):
    ch = expect(200, call("POST", "/api/auth/challenge", body={"login": name}), "challenge")
    sig = keytool("login", name, ch["nonce"])["signature"]
    return call("POST", "/api/auth/login", body={"challengeId": ch["challengeId"], "signature": sig})


server = None


def start_server():
    global server
    env = dict(os.environ, CRM_SETUP_CODE=SETUP_CODE)
    server = subprocess.Popen([A.server, "--port", A.port, "--address", "127.0.0.1", "--db-host", A.pg_host, "--db-port", A.pg_port,
                               "--db-name", A.db, "--db-user", "crm_e2e_api", "--auth-rate-limit", "100000"], env=env, stdout=open(A.server_log, "a"), stderr=subprocess.STDOUT)
    for _ in range(100):
        try:
            if call("GET", "/api/health")[0] == 200:
                return
        except OSError:
            time.sleep(0.1)
        if server.poll() is not None:
            sys.exit("server did not start (see --server-log)")
    sys.exit("server did not answer")


def stop_server():
    if server and server.poll() is None:
        server.terminate()
        server.wait(10)


def main():
    # ---- database -----------------------------------------------------------------
    psql("postgres", "-c", f"DROP DATABASE IF EXISTS {A.db}")
    psql("postgres", "-c", f"CREATE DATABASE {A.db}")
    if psql("postgres", "-c", "SELECT 1 FROM pg_roles WHERE rolname = 'crm_e2e_api'").stdout.strip() != "1":
        psql("postgres", "-c", "CREATE ROLE crm_e2e_api LOGIN")
    for f in ("schema.sql", "seed_roles.sql"):
        psql(A.db, "-f", os.path.join(ROOT, "database", f))
    psql(A.db, "-v", "api_role=crm_e2e_api", "-f", os.path.join(ROOT, "database", "api_role.sql"))

    # The server must refuse a role that would bypass row-level security.
    r = subprocess.run([A.server, "--port", A.port, "--db-host", A.pg_host, "--db-port", A.pg_port, "--db-name", A.db,
                        "--db-user", A.pg_admin], capture_output=True, text=True, timeout=30)
    ok(r.returncode == 1 and "row-level security" in r.stdout, "server must refuse a superuser database role")

    start_server()

    # ---- first super admin, then users ----------------------------------------------
    expect(403, register("admin", setupCode="wrong"), "wrong setup code")
    expect(201, register("admin", setupCode=SETUP_CODE), "first admin")
    admin = expect(200, login("admin"), "admin login")["token"]
    expect(403, register("admin2", setupCode=SETUP_CODE), "setup code is one-time")
    me = expect(200, call("GET", "/api/me", admin), "me")
    ok(me["user"]["roles"] == ["SUPER_ADMIN"], "admin role")
    expect(401, call("GET", "/api/me", "x" * 43), "bad token")

    def make_user(name, roles, **fields):
        uid = expect(201, register(name, **fields), f"register {name}")["userId"]
        expect(403, login(name), f"{name} cannot sign in before approval")
        expect(200, call("POST", f"/api/users/{uid}/approve", admin, {"roles": roles}), f"approve {name}")
        return expect(200, login(name), f"{name} login")["token"]

    crm = make_user("crm", ["CHN_CRM_MANAGER"], party="CHENNAI")
    svc = make_user("svc", ["CHN_SERVICE_MANAGER"], party="CHENNAI")
    inv = admin   # there is no inventory manager any more (Maris, 24 Dec 2026): the super admin does that work
    fin = make_user("fin", ["CHN_FINANCE_MANAGER"], party="CHENNAI")

    # ---- masters --------------------------------------------------------------------
    expect(403, call("POST", "/api/dealers", crm, {"legalName": "X"}), "CRM manager cannot edit masters")
    dealer_a = expect(201, call("POST", "/api/dealers", admin, {"legalName": "Test Dealer A"}), "dealer A")["dealer"]
    dealer_b = expect(201, call("POST", "/api/dealers", admin, {"legalName": "Test Dealer B"}), "dealer B")["dealer"]
    ok(dealer_a["dealerCode"].startswith("DLR-"), "generated dealer code")
    for code in ("90000001", "90000002"):   # one dealer, two SAP codes
        expect(200, call("POST", f"/api/dealers/{dealer_a['dealerId']}/sap-codes", admin, {"sapVendorCode": code}), "sap code")
    expect(200, call("POST", f"/api/dealers/{dealer_b['dealerId']}/sap-codes", admin, {"sapVendorCode": "90000003"}), "sap code B")
    cust = expect(201, call("POST", "/api/customers", admin, {"name": "Test Farmer Co", "customerType": "OTHER"}), "customer")["customer"]
    cust2 = expect(201, call("POST", "/api/customers", admin, {"name": "Other Customer", "customerType": "OTHER"}), "customer 2")["customer"]
    expect(201, call("POST", "/api/models", admin, {"modelCode": "T10", "modelName": "TEST-10", "segment": "Agri"}), "model")
    today = time.strftime("%Y-%m-%d")
    drone = expect(201, call("POST", "/api/drones", admin, {"serialNo": "TESTSN0001", "uin": "UATEST0001", "modelCode": "T10",
                                                            "customerId": cust["customerId"], "saleInvoiceDate": today}), "drone")["drone"]
    ok(drone["warrantyStatus"] == "In Warranty" and drone["warrantyExpiry"] is not None, "warranty computed (invoice date + 366 days)")
    old = expect(201, call("POST", "/api/drones", admin, {"serialNo": "TESTSN0002", "modelCode": "T10", "customerId": cust2["customerId"],
                                                          "saleInvoiceDate": "2020-01-01"}), "old drone")["drone"]
    ok(old["warrantyStatus"] == "Out Of Warranty", "expired warranty computed")
    comp = expect(201, call("POST", "/api/components", admin, {"materialCode": "T-100", "description": "Test top plate"}), "component")["component"]
    comp2 = expect(201, call("POST", "/api/components", admin, {"materialCode": "T-200", "description": "Test arm"}), "component 2")["component"]
    cid, cid2 = comp["componentId"], comp2["componentId"]
    wh_c = expect(201, call("POST", "/api/warehouses", admin, {"warehouseCode": "CHN-1", "owner": "CHENNAI", "name": "Chennai stores"}), "wh")["warehouse"]["warehouseId"]
    wh_a = expect(201, call("POST", "/api/warehouses", admin, {"warehouseCode": "A-1", "owner": "DEALER", "dealerId": dealer_a["dealerId"], "name": "Dealer A"}), "wh A")["warehouse"]["warehouseId"]
    wh_b = expect(201, call("POST", "/api/warehouses", admin, {"warehouseCode": "B-1", "owner": "DEALER", "dealerId": dealer_b["dealerId"], "name": "Dealer B"}), "wh B")["warehouse"]["warehouseId"]

    # A price list arrives as a DRAFT (as database/load_staging.sql loads it) and is approved in the CRM.
    sql("INSERT INTO price_lists (name, effective_from) VALUES ('Test list', current_date - 30);"
        f"INSERT INTO component_prices (price_list_id, component_id, procurement_cost, dealer_price, gst_rate, dealer_margin_pct)"
        f" VALUES (1, {cid}, 700, 1000, 0.18, 0.20), (1, {cid2}, 300, 500, 0.05, 0.20)")
    a_admin = make_user("a_admin", ["DEALER_ADMIN"], party="DEALER", dealerCode=dealer_a["dealerCode"])
    a_tech = make_user("a_tech", ["DEALER_TECHNICIAN"], party="DEALER", dealerCode=dealer_a["dealerCode"])
    a_acc = make_user("a_acc", ["DEALER_ACCOUNTS"], party="DEALER", dealerCode=dealer_a["dealerCode"])
    b_admin = make_user("b_admin", ["DEALER_ADMIN"], party="DEALER", dealerCode=dealer_b["dealerCode"])
    customer = make_user("farmer", ["CUSTOMER"], party="CUSTOMER", customerCode=cust["customerCode"])
    other_customer = make_user("farmer2", ["CUSTOMER"], party="CUSTOMER", customerCode=cust2["customerCode"])

    ok(expect(200, call("GET", "/api/prices", a_admin), "prices before approval")["prices"] == [], "a draft price list is not in force")
    expect(403, call("POST", "/api/price-lists/1/approve", fin), "finance cannot approve price lists")
    expect(200, call("POST", "/api/price-lists/1/approve", inv), "approve price list")
    p = expect(200, call("GET", "/api/prices", fin), "prices finance")["prices"][0]
    ok(p["procurementCost"] == 700 and p["dealerPrice"] == 1000 and p["customerBasicPrice"] == 1200 and p["customerPriceInclGst"] == 1416, "Chennai sees cost and computed prices")
    p = expect(200, call("GET", "/api/prices", a_admin), "prices dealer")["prices"][0]
    ok("procurementCost" not in p and p["dealerPrice"] == 1000, "dealer sees dealer price, not Dhaksha's cost")
    p = expect(200, call("GET", "/api/prices", a_tech), "prices technician")["prices"][0]
    ok("dealerPrice" not in p and "dealerMarginPct" not in p and "procurementCost" not in p and p["customerBasicPrice"] == 1200, "technician sees customer prices only")
    p = expect(200, call("GET", "/api/prices", customer), "prices customer")["prices"][0]
    ok(set(p) == {"componentId", "materialCode", "description", "hsnCode", "uom", "gstRate", "customerPriceInclGst", "imageVersion"}, "customer sees only the customer price")

    # dealer admin manages only its own users
    users = expect(200, call("GET", "/api/users", a_admin), "dealer users")["users"]
    ok({u["login"] for u in users} == {"a_admin", "a_tech", "a_acc"}, "dealer admin lists own users only")
    b_uid = [u for u in expect(200, call("GET", "/api/users", admin), "all users")["users"] if u["login"] == "b_admin"][0]["userId"]
    expect(404, call("POST", f"/api/users/{b_uid}/status", a_admin, {"status": "BLOCKED"}), "dealer admin cannot touch another dealer's user")
    tech_uid = [u for u in users if u["login"] == "a_tech"][0]["userId"]
    expect(400, call("PUT", f"/api/users/{tech_uid}/roles", a_admin, {"roles": ["CHN_FINANCE_MANAGER"]}), "a dealer user cannot be given a Chennai role")

    # ---- crash: report, duplicate, assignment ----------------------------------------
    now = time.strftime("%Y-%m-%dT%H:%M:%S+05:30", time.localtime(time.time() - 3600))
    ref = str(uuid.uuid4())
    report = {"serialNo": "testsn0001", "crashAt": now, "description": "Hit a tree", "pilotName": "Test Pilot", "clientRef": ref}
    expect(404, call("POST", "/api/crashes", other_customer, report), "customer cannot report on someone else's drone")
    expect(403, call("POST", "/api/crashes", a_acc, report), "dealer accounts role cannot report a crash")
    crash = expect(201, call("POST", "/api/crashes", customer, report), "report crash")["crash"]
    crash_id = crash["crashId"]
    year = time.strftime("%Y")
    ok(crash["crashNo"] == f"DHK-CR-{year}-00001" and crash["status"] == "REPORTED" and crash["source"] == "CUSTOMER_APP", "crash number and state")
    again = expect(200, call("POST", "/api/crashes", customer, report), "offline retry")
    ok(again["alreadyReported"] and again["crash"]["crashId"] == crash_id, "same clientRef does not create a second crash")
    dup = expect(201, call("POST", "/api/crashes", crm, {"droneId": drone["droneId"], "crashAt": now, "description": "Phone report"}), "second report")["crash"]
    ok([d["crashId"] for d in dup["possibleDuplicates"]] == [crash_id], "duplicate check on drone and time")
    expect(200, call("POST", f"/api/crashes/{dup['crashId']}/duplicate", crm, {"duplicateOfCrashId": crash_id}), "mark duplicate")

    ok(expect(200, call("GET", "/api/crashes", a_admin), "list A")["crashes"] == [], "dealer sees no unassigned crash")
    expect(404, call("GET", f"/api/crashes/{crash_id}", a_admin), "dealer cannot open an unassigned crash")
    expect(404, call("GET", f"/api/crashes/{crash_id}", other_customer), "other customer cannot open the crash")
    expect(409, call("POST", f"/api/crashes/{crash_id}/assign", crm, {"dealerId": dealer_a["dealerId"]}), "assign needs acknowledgement first")
    expect(403, call("POST", f"/api/crashes/{crash_id}/status", fin, {"to": "ACKNOWLEDGED"}), "finance cannot acknowledge")
    expect(200, call("POST", f"/api/crashes/{crash_id}/status", crm, {"to": "ACKNOWLEDGED"}), "acknowledge")
    expect(409, call("POST", f"/api/crashes/{crash_id}/status", crm, {"to": "CLOSED"}), "illegal jump")
    expect(200, call("POST", f"/api/crashes/{crash_id}/assign", crm, {"dealerId": dealer_a["dealerId"], "reason": "nearest"}), "assign")
    ok(len(expect(200, call("GET", "/api/crashes", a_admin), "list A")["crashes"]) == 1, "assigned dealer now sees the crash")
    ok(expect(200, call("GET", "/api/crashes", b_admin), "list B")["crashes"] == [], "the other dealer sees nothing")
    expect(404, call("GET", f"/api/crashes/{crash_id}", b_admin), "other dealer cannot open the crash")
    ok(expect(200, call("GET", "/api/notifications", a_admin), "notifications")["notifications"][0]["eventType"] == "CRASH_ASSIGNED", "dealer notified")

    # ---- inspection and repair approval ----------------------------------------------
    insp = {"findings": "Top plate cracked", "items": [{"componentId": cid, "action": "REPLACE", "qty": 1}], "clientRef": str(uuid.uuid4())}
    c = expect(200, call("POST", f"/api/crashes/{crash_id}/inspection", a_tech, insp), "save inspection")["crash"]
    ok(c["status"] == "FIELD_INSPECTION", "inspection started")
    expect(403, call("POST", "/api/invoices", a_tech, {"crashId": crash_id}), "technician cannot start invoices")
    c = expect(200, call("POST", f"/api/crashes/{crash_id}/inspection", a_tech, dict(insp, submit=True)), "submit assessment")["crash"]
    ok(c["status"] == "ASSESSMENT_SUBMITTED" and c["warrantyBasis"] == "IN_WARRANTY", "assessment submitted, warranty basis from drone dates")
    expect(409, call("POST", "/api/invoices", a_acc, {"crashId": crash_id}), "no invoice before the repair is approved")
    expect(403, call("POST", f"/api/crashes/{crash_id}/repair-decision", a_admin, {"approve": True}), "dealer cannot approve its own repair")
    expect(200, call("POST", f"/api/crashes/{crash_id}/repair-decision", crm, {"approve": True}), "approve repair")

    # ---- stock: opening, parts request, dispatch, receive -----------------------------
    expect(403, call("POST", "/api/inventory/transactions", a_admin, {"type": "OPENING", "warehouseId": wh_a, "componentId": cid, "qty": 5, "ownership": "DEALER_OWNED"}), "dealer cannot adjust stock")
    expect(201, call("POST", "/api/inventory/transactions", inv, {"type": "OPENING", "warehouseId": wh_c, "componentId": cid, "qty": 10}), "opening Chennai")
    expect(201, call("POST", "/api/inventory/transactions", inv, {"type": "OPENING", "warehouseId": wh_a, "componentId": cid2, "qty": 2, "ownership": "DEALER_OWNED"}), "opening dealer")
    expect(409, call("POST", "/api/inventory/transactions", inv, {"type": "OUTWARD", "warehouseId": wh_c, "componentId": cid, "qty": 11}), "stock cannot go negative")
    expect(200, call("POST", f"/api/crashes/{crash_id}/status", a_tech, {"to": "PARTS_REQUESTED"}), "parts requested")
    pr = expect(201, call("POST", "/api/parts-requests", a_admin, {"crashId": crash_id, "lines": [{"componentId": cid, "qty": 2}], "submit": True}), "parts request")["partsRequest"]
    pr_id = pr["partsRequestId"]
    ok(pr["requestNo"] == f"DHK-PR-{year}-00001" and pr["status"] == "SUBMITTED", "request number")
    expect(404, call("GET", f"/api/parts-requests/{pr_id}", b_admin), "other dealer cannot see the request")
    transfer_body = {"partsRequestId": pr_id, "fromWarehouseId": wh_c, "toWarehouseId": wh_a, "toOwnership": "CONSIGNMENT",
                     "lines": [{"componentId": cid, "qty": 2}], "courier": "Test courier"}
    expect(409, call("POST", "/api/transfers", inv, transfer_body), "dispatch needs approval first")
    expect(200, call("POST", f"/api/parts-requests/{pr_id}/decision", inv, {"approve": True}), "approve request")
    expect(400, call("POST", "/api/transfers", inv, dict(transfer_body, toWarehouseId=wh_b)), "cannot dispatch to another dealer's warehouse")
    expect(409, call("POST", "/api/transfers", inv, dict(transfer_body, lines=[{"componentId": cid, "qty": 3}])), "cannot send more than requested")
    tr = expect(201, call("POST", "/api/transfers", inv, transfer_body), "dispatch")["transfer"]
    bal = expect(200, call("GET", f"/api/inventory/balances?componentId={cid}", inv), "balances")["balances"]
    by_wh = {b["warehouseId"]: b for b in bal}
    ok(by_wh[wh_c]["physicalQty"] == 8 and by_wh[wh_a]["inTransitQty"] == 2 and by_wh[wh_a]["physicalQty"] == 0, "stock left Chennai and is in transit")
    expect(404, call("POST", f"/api/transfers/{tr['transferId']}/receive", b_admin, {}), "another dealer cannot receive it")
    expect(200, call("POST", f"/api/transfers/{tr['transferId']}/receive", a_tech, {}), "receive")
    bal = expect(200, call("GET", "/api/inventory/balances", a_admin), "dealer balances")["balances"]
    ok({b["warehouseId"] for b in bal} == {wh_a}, "dealer sees only its own warehouse")
    ok([b for b in bal if b["componentId"] == cid][0]["physicalQty"] == 2 and [b for b in bal if b["componentId"] == cid][0]["ownership"] == "CONSIGNMENT", "received as consignment stock")
    ok(expect(200, call("GET", f"/api/parts-requests/{pr_id}", a_admin), "request")["partsRequest"]["status"] == "RECEIVED", "request received")

    # ---- without an inventory manager the super admin runs the parts requests (Maris, 24 Dec 2026) ---
    pr0 = expect(201, call("POST", "/api/parts-requests", a_admin, {"lines": [{"componentId": cid, "qty": 1}], "submit": True}), "request for the super admin")["partsRequest"]["partsRequestId"]
    expect(200, call("POST", f"/api/parts-requests/{pr0}/decision", admin, {"approve": True}), "the super admin approves a parts request")
    expect(201, call("POST", "/api/transfers", admin, {"partsRequestId": pr0, "fromWarehouseId": wh_c, "toWarehouseId": wh_a, "toOwnership": "DEALER_OWNED", "lines": [{"componentId": cid, "qty": 1}]}),
           "the super admin dispatches it")
    pr0b = expect(201, call("POST", "/api/parts-requests", a_admin, {"lines": [{"componentId": cid, "qty": 1}], "submit": True}), "another request")["partsRequest"]["partsRequestId"]
    ok(expect(200, call("POST", f"/api/parts-requests/{pr0b}/decision", admin, {"approve": False, "remarks": "Not needed"}), "the super admin rejects a parts request")["partsRequest"]["status"] == "REJECTED",
       "rejected by the super admin")
    expect(403, call("POST", "/api/parts-requests", customer, {"lines": [{"componentId": cid, "qty": 1}], "submit": True}), "a customer cannot raise a parts request")

    # ---- parts invoice: the super admin bills the dealer for bought parts on a parts request ------
    # (Maris, 24 Dec 2026: super admin only, dealer price plus GST, bought parts only, the real GST invoice)
    pv = expect(200, call("GET", f"/api/parts-requests/{pr_id}/invoice-preview", admin), "invoice preview of a consignment dispatch")
    ok(pv["lines"] == [] and any("Nothing to invoice" in x for x in pv["problems"]), "consignment parts are not invoiced")
    pr2 = expect(201, call("POST", "/api/parts-requests", a_admin, {"lines": [{"componentId": cid, "qty": 3}], "submit": True}), "second parts request")["partsRequest"]
    pr2_id = pr2["partsRequestId"]
    expect(200, call("POST", f"/api/parts-requests/{pr2_id}/decision", inv, {"approve": True}), "approve second request")
    expect(201, call("POST", "/api/transfers", inv, {"partsRequestId": pr2_id, "fromWarehouseId": wh_c, "toWarehouseId": wh_a, "toOwnership": "DEALER_OWNED", "lines": [{"componentId": cid, "qty": 2}]}), "dispatch bought parts")
    expect(403, call("GET", f"/api/parts-requests/{pr2_id}/invoice-preview", crm), "the CRM manager cannot raise a parts invoice")
    expect(403, call("POST", f"/api/parts-requests/{pr2_id}/invoice", fin, {}), "nor can finance")
    expect(403, call("POST", f"/api/parts-requests/{pr2_id}/invoice", a_admin, {}), "nor can the dealer")
    pv = expect(200, call("GET", f"/api/parts-requests/{pr2_id}/invoice-preview", admin), "invoice preview")
    ok(len(pv["lines"]) == 1 and pv["lines"][0]["qty"] == 2 and any("Dhaksha's GSTIN" in x for x in pv["problems"]) and any("dealer's GSTIN" in x for x in pv["problems"]),
       "the preview lists the 2 dispatched parts and says what is missing: Dhaksha's and the dealer's GSTIN")
    expect(409, call("POST", f"/api/parts-requests/{pr2_id}/invoice", admin, {}), "an invoice with missing details is refused")
    expect(400, call("PUT", "/api/company", admin, {"legalName": "Test Seller Pvt Ltd", "address": "1 Test Road, Chennai", "gstin": "NOTAGSTIN"}), "a wrong GSTIN is refused")
    expect(403, call("PUT", "/api/company", fin, {"legalName": "X", "address": "Y", "gstin": "33AAAAA0000A1Z5"}), "only the super admin sets the company details")
    expect(200, call("PUT", "/api/company", admin, {"legalName": "Test Seller Pvt Ltd", "address": "1 Test Road, Chennai", "gstin": "33aaaaa0000a1z5",
                                                    "bankName": "Test Bank", "bankAccount": "000111", "bankIfsc": "TEST0000001"}), "company details")
    hsn_before = [x for x in call("GET", "/api/components", admin)[1]["components"] if x["componentId"] == cid][0].get("hsnCode")
    expect(200, call("PUT", f"/api/components/{cid}", admin, {"hsnCode": ""}), "take the HSN code away")
    r_ = call("POST", f"/api/parts-requests/{pr2_id}/invoice", admin, {"dealerGstin": "33BBBBB1111B1Z6", "dealerAddress": "2 Dealer Street, Erode"})
    ok(r_[0] == 409 and "HSN" in r_[1]["error"], "a material without HSN code cannot be invoiced")
    expect(200, call("PUT", f"/api/components/{cid}", admin, {"hsnCode": hsn_before or "88079000"}), "HSN code back")
    expect(400, call("POST", f"/api/parts-requests/{pr2_id}/invoice", admin, {"dealerGstin": "123"}), "a wrong dealer GSTIN is refused")
    price_row = [x for x in call("GET", "/api/prices", fin)[1]["prices"] if x["componentId"] == cid][0]
    dp, rate = round(float(price_row["dealerPrice"]), 2), float(price_row["gstRate"])
    pi = expect(201, call("POST", f"/api/parts-requests/{pr2_id}/invoice", admin, {"dealerGstin": "33BBBBB1111B1Z6", "dealerAddress": "2 Dealer Street, Erode"}), "raise the parts invoice")["partsInvoice"]
    pi_id = pi["partsInvoiceId"]
    taxable = round(2 * dp, 2); tax = round(taxable * rate, 2)
    ok(pi["invoiceNo"] == f"DPI-{year}-00001" and len(pi["invoiceNo"]) <= 16 and pi["status"] == "ISSUED" and pi["paymentStatus"] == "UNPAID", "invoice number within the 16 characters GST allows")
    ok(float(pi["taxableTotal"]) == taxable and round(float(pi["cgst"]) + float(pi["sgst"]), 2) == tax and float(pi["igst"]) == 0 and pi["interState"] is False
       and round(float(pi["total"]), 2) == round(taxable + tax, 2) and pi["placeOfSupply"] == "33", "same state: dealer price, CGST + SGST, place of supply")
    full = expect(200, call("GET", f"/api/parts-invoices/{pi_id}", a_admin), "the dealer opens its invoice")["partsInvoice"]
    ok(full["lines"][0]["hsnCode"] and full["lines"][0]["qty"] == 2 and full["buyer"]["gstin"] == "33BBBBB1111B1Z6" and full["seller"]["gstin"] == "33AAAAA0000A1Z5"
       and full["amountInWords"].startswith("Rupees ") and full["amountInWords"].endswith("Only"), "the invoice keeps seller, buyer, HSN and the amount in words")
    ok(len(expect(200, call("GET", "/api/parts-invoices", a_admin), "dealer's parts invoices")["partsInvoices"]) == 1, "the dealer sees its invoice")
    ok(expect(200, call("GET", "/api/parts-invoices", b_admin), "other dealer's parts invoices")["partsInvoices"] == [], "another dealer does not")
    expect(404, call("GET", f"/api/parts-invoices/{pi_id}", b_admin), "another dealer cannot open it")
    expect(403, call("GET", "/api/parts-invoices", customer), "a customer has no parts invoices")
    doc = expect(200, call("GET", f"/api/parts-invoices/{pi_id}/document", a_admin), "printable invoice")
    ok("TAX INVOICE" in doc["html"] and pi["invoiceNo"] in doc["html"] and "CGST" in doc["html"] and "33AAAAA0000A1Z5" in doc["html"] and "Tamil Nadu" in doc["html"]
       and doc["fileName"].endswith(".html"), "the printable page is a tax invoice with number, GSTINs, CGST/SGST and place of supply")
    ok([x["invoiceNo"] for x in call("GET", f"/api/parts-requests/{pr2_id}", a_admin)[1]["partsRequest"]["partsInvoices"]] == [pi["invoiceNo"]], "the parts request shows its invoice")
    ok(any("Nothing to invoice" in x for x in call("GET", f"/api/parts-requests/{pr2_id}/invoice-preview", admin)[1]["problems"]), "the same parts are not invoiced twice")
    # payments: entries, never edits
    expect(403, call("POST", f"/api/parts-invoices/{pi_id}/payments", a_admin, {"amount": 10}), "the dealer cannot record a payment")
    expect(403, call("POST", f"/api/parts-invoices/{pi_id}/payments", fin, {"amount": 10}), "nor finance")
    expect(409, call("POST", f"/api/parts-invoices/{pi_id}/payments", admin, {"amount": float(pi["total"]) + 1}), "more than the invoice is refused")
    paid = expect(201, call("POST", f"/api/parts-invoices/{pi_id}/payments", admin, {"amount": 100, "reference": "UTR-PI-1", "mode": "NEFT"}), "part payment")["partsInvoice"]
    ok(paid["paymentStatus"] == "PARTLY_PAID" and round(float(paid["balance"]), 2) == round(float(pi["total"]) - 100, 2) and len(paid["payments"]) == 1, "partly paid, balance worked out")
    expect(409, call("POST", f"/api/parts-invoices/{pi_id}/cancel", admin, {"reason": "test"}), "a paid invoice cannot be cancelled")
    expect(400, call("POST", f"/api/parts-invoices/{pi_id}/payments", admin, {"kind": "REVERSAL", "amount": 100}), "a reversal needs a reason")
    expect(409, call("POST", f"/api/parts-invoices/{pi_id}/payments", admin, {"kind": "REVERSAL", "amount": 500, "remarks": "x"}), "cannot reverse more than was paid")
    back = expect(201, call("POST", f"/api/parts-invoices/{pi_id}/payments", admin, {"kind": "REVERSAL", "amount": 100, "remarks": "Entered on the wrong invoice"}), "reversal")["partsInvoice"]
    ok(back["paymentStatus"] == "UNPAID" and len(back["payments"]) == 2, "a reversal stands beside the payment")
    ok(sql("UPDATE parts_invoice_payments SET amount = 1", check=False).returncode != 0, "payments of parts invoices cannot be edited")
    ok(sql("UPDATE parts_invoice_lines SET qty = 1", check=False).returncode != 0, "lines of an issued invoice cannot be edited")
    settled = expect(201, call("POST", f"/api/parts-invoices/{pi_id}/payments", admin, {"amount": float(pi["total"]), "reference": "UTR-PI-2"}), "full payment")["partsInvoice"]
    ok(settled["paymentStatus"] == "PAID" and float(settled["balance"]) == 0, "fully paid")
    # the rest of the request, for a dealer in another state: IGST. Then cancel it.
    expect(201, call("POST", "/api/transfers", inv, {"partsRequestId": pr2_id, "fromWarehouseId": wh_c, "toWarehouseId": wh_a, "toOwnership": "DEALER_OWNED", "lines": [{"componentId": cid, "qty": 1}]}), "dispatch the rest")
    pi2 = expect(201, call("POST", f"/api/parts-requests/{pr2_id}/invoice", admin, {"dealerGstin": "29BBBBB1111B1Z6"}), "second invoice, other state")["partsInvoice"]
    ok(pi2["invoiceNo"] == f"DPI-{year}-00002" and pi2["interState"] is True and float(pi2["igst"]) == round(round(dp, 2) * rate, 2) and float(pi2["cgst"]) == 0
       and pi2["placeOfSupply"] == "29", "other state: IGST, next number")
    ok("IGST" in call("GET", f"/api/parts-invoices/{pi2['partsInvoiceId']}/document", admin)[1]["html"], "the printable page shows IGST")
    ok(call("GET", f"/api/parts-invoices/{pi_id}", admin)[1]["partsInvoice"]["buyer"]["gstin"] == "33BBBBB1111B1Z6", "an issued invoice keeps the dealer's details of its day")
    expect(400, call("POST", f"/api/parts-invoices/{pi2['partsInvoiceId']}/cancel", admin, {}), "cancelling needs a reason")
    expect(403, call("POST", f"/api/parts-invoices/{pi2['partsInvoiceId']}/cancel", fin, {"reason": "x"}), "only the super admin cancels")
    gone = expect(200, call("POST", f"/api/parts-invoices/{pi2['partsInvoiceId']}/cancel", admin, {"reason": "Wrong GSTIN"}), "cancel")["partsInvoice"]
    ok(gone["status"] == "CANCELLED" and gone["paymentStatus"] == "CANCELLED", "cancelled, the number stays used")
    ok(call("GET", f"/api/parts-requests/{pr2_id}/invoice-preview", admin)[1]["lines"][0]["qty"] == 1, "the parts of a cancelled invoice can be invoiced again")
    expect(200, call("PUT", f"/api/dealers/{dealer_a['dealerId']}", admin, {"gstin": "33BBBBB1111B1Z6"}), "dealer GSTIN back")
    expect(200, call("POST", f"/api/crashes/{crash_id}/status", a_tech, {"to": "PARTS_AVAILABLE"}), "parts available")
    expect(200, call("POST", f"/api/crashes/{crash_id}/status", a_tech, {"to": "REPAIR_IN_PROGRESS"}), "repair in progress")

    # ---- parts on the crash: reserve, consume ------------------------------------------
    part = {"componentId": cid, "qty": 1, "warehouseId": wh_a, "ownership": "CONSIGNMENT"}
    expect(403, call("POST", f"/api/crashes/{crash_id}/parts", a_acc, part), "accounts role does not record parts")
    expect(404, call("POST", f"/api/crashes/{crash_id}/parts", b_admin, part), "other dealer cannot record parts")
    expect(409, call("POST", f"/api/crashes/{crash_id}/parts", a_tech, dict(part, qty=3)), "cannot reserve more than is in stock")
    expect(404, call("POST", f"/api/crashes/{crash_id}/parts", a_tech, dict(part, warehouseId=wh_b)), "cannot use another dealer's warehouse")
    res = expect(201, call("POST", f"/api/crashes/{crash_id}/parts", a_tech, part), "reserve part")
    invoice_id = res["invoiceId"]
    line = res["parts"][0]
    ok(line["stockStatus"] == "RESERVED" and "dealerPrice" not in line and line["customerPrice"] == 1200, "technician sees the part without dealer price")
    res2 = expect(201, call("POST", f"/api/crashes/{crash_id}/parts", a_tech, dict(part, componentId=cid2, ownership="DEALER_OWNED", action="CONSUME")), "consume dealer-owned part")
    line2 = [l for l in res2["parts"] if l["componentId"] == cid2][0]
    # second part turns out not to be needed: remove it and put the stock back
    expect(200, call("DELETE", f"/api/crashes/{crash_id}/parts/{line2['lineId']}?returnStock=1", a_tech), "remove part, return stock")
    bal = {(b["componentId"], b["ownership"]): b for b in expect(200, call("GET", "/api/inventory/balances", a_admin), "balances")["balances"]}
    ok(bal[(cid2, "DEALER_OWNED")]["physicalQty"] == 2 and bal[(cid, "CONSIGNMENT")]["reservedQty"] == 1 and bal[(cid, "CONSIGNMENT")]["availableQty"] == 1, "balances after reserve and return")

    invoice = expect(200, call("GET", f"/api/invoices/{invoice_id}", a_acc), "invoice")["invoice"]
    ok(invoice["invoiceNo"] == f"DHK-INV-{year}-00001" and invoice["status"] == "DRAFT" and invoice["billTo"] == "DHAKSHA", "draft invoice created with the first part")
    ok(invoice["sapVendorCode"] is None, "dealer with two SAP codes must choose one")
    expect(403, call("GET", f"/api/invoices/{invoice_id}", a_tech), "technician has no invoice access")
    expect(404, call("GET", f"/api/invoices/{invoice_id}", b_admin), "other dealer cannot open the invoice")
    expect(403, call("GET", f"/api/invoices/{invoice_id}", customer), "customer has no invoice access")
    expect(409, call("POST", "/api/invoices", a_acc, {"crashId": crash_id}), "one invoice per crash")
    expect(400, call("PUT", f"/api/invoices/{invoice_id}", a_acc, {"sapVendorCode": "90000003"}), "cannot use another dealer's SAP code")
    expect(200, call("PUT", f"/api/invoices/{invoice_id}", a_acc, {"sapVendorCode": "90000002", "dealerInvoiceRef": "A/26/001"}), "choose SAP code")
    expect(201, call("POST", f"/api/invoices/{invoice_id}/service-charges", a_acc, {"chargeType": "REPAIR", "amount": 2000, "gstRate": 0.18, "note": "Top plate replacement"}), "service charge")
    expect(201, call("POST", f"/api/invoices/{invoice_id}/allowances", a_acc, {"category": "TRAVEL", "amount": 500, "km": 60}), "travel")
    invoice = expect(201, call("POST", f"/api/invoices/{invoice_id}/allowances", a_acc, {"category": "FOOD", "amount": 300}), "food")["invoice"]
    food_line = [l for l in invoice["revisions"][0]["allowances"] if l["category"] == "FOOD"][0]["lineId"]
    claimed = invoice["revisions"][0]["claimed"]
    # part: DP 1000 + margin 200, GST 18% on 1200 = 216; service 2000 + GST 360
    ok(claimed == {"COMPONENT": 1000, "DEALER_MARGIN": 200, "SERVICE": 2000, "TRAVEL": 500, "FOOD": 300, "ACCOMMODATION": 0, "OTHER_EXPENSE": 0, "TAX": 576, "total": 4576}, f"claimed totals {claimed}")

    expect(409, call("POST", f"/api/invoices/{invoice_id}/submit", a_acc, {}), "cannot submit with a part only reserved")
    expect(200, call("POST", f"/api/crashes/{crash_id}/parts/{line['lineId']}/consume", a_tech, {}), "use the reserved part")
    expect(409, call("POST", f"/api/invoices/{invoice_id}/submit", a_acc, {}), "cannot submit before the repair is completed")
    for to in ("REPAIR_COMPLETED", "CUSTOMER_HANDOVER", "QC_PENDING"):
        expect(200, call("POST", f"/api/crashes/{crash_id}/status", a_tech, {"to": to}), to)
    expect(403, call("POST", f"/api/crashes/{crash_id}/status", a_tech, {"to": "CLOSED"}), "dealer cannot pass QC")
    expect(200, call("POST", f"/api/crashes/{crash_id}/status", svc, {"to": "CLOSED", "qcCategory": "Component Failure"}), "QC and close")
    c = expect(200, call("GET", f"/api/crashes/{crash_id}", customer), "customer view")["crash"]
    ok(c["status"] == "CLOSED" and c["invoice"] is None and "inspections" not in c and len(c["history"]) >= 12, "customer sees status trail but no invoice")

    # ---- invoice: submit, lock, clarification, revision ---------------------------------
    invoice = expect(200, call("POST", f"/api/invoices/{invoice_id}/submit", a_acc, {}), "submit V1")["invoice"]
    ok(invoice["status"] == "SUBMITTED" and invoice["firstSubmittedAt"] and invoice["sla"]["band"] == "GREEN" and invoice["sla"]["ageDays"] == 0, "SLA clock started")
    first_submitted = invoice["firstSubmittedAt"]
    expect(409, call("POST", f"/api/invoices/{invoice_id}/allowances", a_acc, {"category": "FOOD", "amount": 1}), "submitted revision is locked")
    expect(409, call("POST", f"/api/crashes/{crash_id}/parts", a_tech, part), "no new parts on a locked revision")
    ok(sql("UPDATE invoice_allowances SET amount = 1", check=False).returncode != 0, "database itself refuses edits to a locked revision")
    ok(sql("UPDATE crash_invoices SET first_submitted_at = now() - interval '1 day'", check=False).returncode != 0, "database refuses to move the SLA start")
    expect(403, call("POST", f"/api/invoices/{invoice_id}/approve", svc, {}), "service manager cannot approve financially")
    expect(409, call("POST", f"/api/invoices/{invoice_id}/approve", fin, {}), "approval needs verification state")
    expect(200, call("POST", f"/api/invoices/{invoice_id}/start-verification", svc, {}), "start verification")
    expect(409, call("POST", f"/api/invoices/{invoice_id}/approve", fin, {}), "finance cannot approve before technical verification")
    expect(200, call("POST", f"/api/invoices/{invoice_id}/clarify", svc, {"remarks": "Travel km looks high"}), "clarify")
    expect(403, call("POST", f"/api/invoices/{invoice_id}/revisions", fin, {"reason": "x"}), "only the dealer revises")
    invoice = expect(201, call("POST", f"/api/invoices/{invoice_id}/revisions", a_acc, {"reason": "Corrected travel"}), "start V2")["invoice"]
    v2 = invoice["revisions"][1]
    ok(v2["kind"] == "REVISED" and v2["status"] == "DRAFT" and len(v2["components"]) == 1 and v2["components"][0]["carriedFromLineId"] == line["lineId"], "V2 copies the lines forward")
    travel_v2 = [l for l in v2["allowances"] if l["category"] == "TRAVEL"][0]["lineId"]
    food_v2 = [l for l in v2["allowances"] if l["category"] == "FOOD"][0]["lineId"]
    expect(200, call("DELETE", f"/api/invoices/{invoice_id}/allowances/{travel_v2}", a_acc), "remove travel in V2")
    expect(404, call("DELETE", f"/api/invoices/{invoice_id}/allowances/{food_line}", a_acc), "V1 lines cannot be removed")
    expect(201, call("POST", f"/api/invoices/{invoice_id}/allowances", a_acc, {"category": "TRAVEL", "amount": 400, "km": 48}), "corrected travel")
    invoice = expect(200, call("POST", f"/api/invoices/{invoice_id}/submit", a_acc, {}), "submit V2")["invoice"]
    ok(invoice["status"] == "VERIFICATION_PENDING" and invoice["currentRevision"] == 2 and invoice["firstSubmittedAt"] == first_submitted, "V2 submitted, SLA start unchanged")
    ok([r["status"] for r in invoice["revisions"]] == ["SUPERSEDED", "SUBMITTED"] and invoice["revisions"][0]["locked"], "V1 superseded and still locked")
    ok([e["event"] for e in invoice["slaEvents"]] == ["CLOCK_START", "CLARIFICATION_OUT", "CLARIFICATION_BACK"], "SLA events recorded")

    # ---- approval per category, payments -------------------------------------------------
    expect(200, call("POST", f"/api/invoices/{invoice_id}/verify", svc, {"remarks": "Matches job sheet"}), "technical verification")
    expect(400, call("POST", f"/api/invoices/{invoice_id}/approve", fin, {"amounts": {"SERVICE": 2500}}), "cannot approve more than claimed")
    expect(400, call("POST", f"/api/invoices/{invoice_id}/approve", fin, {"amounts": {"SERVICE": 1500}}), "approving less needs a reason")
    invoice = expect(200, call("POST", f"/api/invoices/{invoice_id}/approve", fin, {"rejectAllowanceIds": [food_v2], "amounts": {"SERVICE": 1500}, "remarks": "Service capped; food bill missing"}), "approve")["invoice"]
    cats = {c["category"]: c for c in invoice["categories"]}
    ok(invoice["status"] == "APPROVED" and cats["COMPONENT"]["approved"] == 1000 and cats["DEALER_MARGIN"]["approved"] == 200 and cats["SERVICE"]["approved"] == 1500
       and cats["TRAVEL"]["approved"] == 400 and cats["FOOD"]["approved"] == 0 and cats["TAX"]["approved"] == 576, f"approved per category {cats}")
    decisions = {l["category"]: l["decision"] for l in invoice["revisions"][1]["allowances"]}
    ok(decisions == {"FOOD": "REJECT", "TRAVEL": "APPROVE"}, "line by line decisions")
    expect(403, call("POST", f"/api/invoices/{invoice_id}/payments", svc, {"category": "COMPONENT", "amount": 1, "paidOn": today, "utr": "X"}), "service manager cannot record payments")
    pay = {"paidOn": today, "utr": "UTR0001", "farmsRef": "FARMS-1", "poNo": "PO-1"}
    expect(409, call("POST", f"/api/invoices/{invoice_id}/payments", fin, dict(pay, category="COMPONENT", amount=1000.01)), "cannot overpay a category")
    expect(409, call("POST", f"/api/invoices/{invoice_id}/payments", fin, dict(pay, category="FOOD", amount=300)), "cannot pay a rejected category")
    r = expect(201, call("POST", f"/api/invoices/{invoice_id}/payments", fin, dict(pay, category="COMPONENT", amount=600)), "part payment")
    ok(r["payment"]["paymentNo"] == f"DHK-PAY-{year}-00001" and r["invoice"]["status"] == "PARTIALLY_PAID", "partially paid")
    ok(sql("UPDATE payment_transactions SET amount = 1", check=False).returncode != 0 and sql("DELETE FROM payment_transactions", check=False).returncode != 0, "payments are append-only in the database")
    for category, amount in (("COMPONENT", 400), ("DEALER_MARGIN", 200), ("SERVICE", 1500), ("TRAVEL", 400)):
        r = expect(201, call("POST", f"/api/invoices/{invoice_id}/payments", fin, dict(pay, category=category, amount=amount)), f"pay {category}")
    ok(r["invoice"]["status"] == "PARTIALLY_PAID", "still open until every category is settled")
    r = expect(201, call("POST", f"/api/invoices/{invoice_id}/payments", fin, dict(pay, category="TAX", amount=576)), "pay tax")
    ok(r["invoice"]["status"] == "FULLY_PAID" and r["invoice"]["fullyPaidAt"] and r["invoice"]["slaEvents"][-1]["event"] == "CLOCK_STOP", "fully paid, clock stopped")
    r = expect(201, call("POST", f"/api/invoices/{invoice_id}/payments", fin, dict(pay, category="TAX", amount=-76, kind="REVERSAL", remarks="Wrong amount")), "reversal")
    ok(r["invoice"]["status"] == "PARTIALLY_PAID" and r["invoice"]["fullyPaidAt"] is None, "a reversal re-opens the invoice")
    expect(201, call("POST", f"/api/invoices/{invoice_id}/payments", fin, dict(pay, category="TAX", amount=76, utr="UTR0002")), "pay again")
    ok(len(expect(200, call("GET", "/api/payments", a_acc), "dealer payments")["payments"]) == 8, "dealer sees its payments")
    ok(expect(200, call("GET", "/api/payments", b_admin), "other dealer payments")["payments"] == [], "other dealer sees no payments")
    ok(expect(200, call("GET", "/api/invoices", b_admin), "other dealer invoices")["invoices"] == [], "other dealer sees no invoices")

    # ---- out-of-warranty crash: billed to the customer; SLA escalation ---------------------
    crash2 = expect(201, call("POST", "/api/crashes", crm, {"serialNo": "TESTSN0002", "crashAt": now, "description": "Pilot error"}), "crash 2")["crash"]["crashId"]
    expect(200, call("POST", f"/api/crashes/{crash2}/status", crm, {"to": "ACKNOWLEDGED"}), "ack 2")
    expect(200, call("POST", f"/api/crashes/{crash2}/assign", crm, {"dealerId": dealer_b["dealerId"]}), "assign 2")
    expect(200, call("POST", f"/api/crashes/{crash2}/inspection", b_admin, {"findings": "Arm bent", "submit": True}), "inspect 2")
    expect(200, call("POST", f"/api/crashes/{crash2}/repair-decision", crm, {"approve": True}), "approve 2")
    for to in ("REPAIR_IN_PROGRESS", "REPAIR_COMPLETED"):
        expect(200, call("POST", f"/api/crashes/{crash2}/status", b_admin, {"to": to}), to)
    inv2 = expect(201, call("POST", "/api/invoices", b_admin, {"crashId": crash2}), "invoice 2")["invoice"]
    ok(inv2["billTo"] == "CUSTOMER" and inv2["sapVendorCode"] == "90000003", "out of warranty is billed to the customer; single SAP code filled in")
    expect(201, call("POST", f"/api/invoices/{inv2['invoiceId']}/service-charges", b_admin, {"chargeType": "REPAIR", "amount": 1000, "gstRate": 0.18}), "service 2")
    expect(200, call("POST", f"/api/invoices/{inv2['invoiceId']}/submit", b_admin, {}), "submit 2")
    expect(404, call("GET", f"/api/invoices/{inv2['invoiceId']}", a_admin), "dealer A cannot open dealer B's invoice")

    # Age the second invoice by 16 days (test only: the guard trigger is bypassed as superuser), restart, let the SLA job run.
    stop_server()
    sql(f"SET session_replication_role = replica; UPDATE crash_invoices SET first_submitted_at = now() - interval '16 days' WHERE invoice_id = {inv2['invoiceId']}")
    sql("INSERT INTO users (login, full_name, party, status) VALUES ('boss', 'Boss', 'CHENNAI', 'ACTIVE'); INSERT INTO user_roles SELECT user_id, 'MANAGEMENT' FROM users WHERE login = 'boss'")
    start_server()
    time.sleep(1.0)
    fin = expect(200, login("fin"), "finance login after restart")["token"]
    board = expect(200, call("GET", "/api/invoices?open=1", fin), "SLA board")["invoices"]
    ok(len(board) == 1 and board[0]["ageDays"] == 16 and board[0]["slaBand"] == "RED", "day 16 is red")
    ok(expect(200, call("GET", "/api/invoices?open=1&band=GREEN", fin), "band filter")["invoices"] == [], "band filter")
    events = sql(f"SELECT string_agg(event || ':' || (detail->>'day'), ',' ORDER BY (detail->>'day')::int) FROM invoice_sla_events WHERE invoice_id = {inv2['invoiceId']} AND event IN ('ESCALATION','BREACH')").stdout.strip()
    ok(events == "ESCALATION:5,ESCALATION:10,ESCALATION:12,ESCALATION:15,BREACH:16", f"escalations raised once each: {events}")
    notes = expect(200, call("GET", "/api/notifications", fin), "finance notifications")["notifications"]
    ok(any(n["eventType"] == "SLA_REMINDER" for n in notes), "finance manager reminded at day 10")
    ok(sql("SELECT count(*) FROM notifications n JOIN users u ON u.user_id = n.recipient_id WHERE u.login = 'boss' AND n.event_type = 'SLA_URGENT'").stdout.strip() == "1", "management alerted at day 15")
    dash = expect(200, call("GET", "/api/dashboard", fin), "dashboard")
    ok(dash["openInvoicesByBand"] == {"RED": 1} and dash["pendingByDealer"][0]["dealerName"] == "Test Dealer B", "dashboard")

    # ---- extra work after approval: a supplementary revision adds to the approved amounts --------
    i2 = inv2["invoiceId"]
    svc = expect(200, login("svc"), "service login after restart")["token"]
    b_admin = expect(200, login("b_admin"), "dealer B login after restart")["token"]
    expect(200, call("POST", f"/api/invoices/{i2}/start-verification", svc, {}), "start verification 2")
    expect(200, call("POST", f"/api/invoices/{i2}/verify", svc, {}), "verify 2")
    expect(200, call("POST", f"/api/invoices/{i2}/approve", fin, {}), "approve 2")
    r = expect(201, call("POST", f"/api/invoices/{i2}/payments", fin, {"category": "SERVICE", "amount": 1000, "paidOn": today, "utr": "UTR0100"}), "pay service 2")
    ok(r["invoice"]["status"] == "PARTIALLY_PAID", "tax still owed")
    expect(409, call("POST", f"/api/invoices/{i2}/revisions", b_admin, {"reason": "More work"}), "supplementary revision only from APPROVED (state diagram)")
    r = expect(201, call("POST", f"/api/invoices/{i2}/payments", fin, {"category": "SERVICE", "amount": -1000, "kind": "REVERSAL", "paidOn": today, "remarks": "Paid too early"}), "reverse")
    ok(r["invoice"]["status"] == "PAYMENT_PROCESSING", "nothing paid: back to payment processing")
    sql(f"SET session_replication_role = replica; UPDATE crash_invoices SET status = 'APPROVED' WHERE invoice_id = {i2}")  # test shortcut to reach APPROVED again
    expect(201, call("POST", f"/api/invoices/{i2}/revisions", b_admin, {"reason": "Extra calibration"}), "supplementary revision")
    expect(201, call("POST", f"/api/invoices/{i2}/service-charges", b_admin, {"chargeType": "LABOUR", "amount": 500, "gstRate": 0.18}), "extra service")
    r = expect(200, call("POST", f"/api/invoices/{i2}/submit", b_admin, {}), "submit supplementary")["invoice"]
    ok(r["status"] == "SUBMITTED" and r["revisions"][1]["kind"] == "SUPPLEMENTARY" and r["sla"]["ageDays"] == 16, "supplementary revision keeps the same SLA clock")
    expect(200, call("POST", f"/api/invoices/{i2}/start-verification", svc, {}), "start verification 2b")
    expect(200, call("POST", f"/api/invoices/{i2}/verify", svc, {}), "verify 2b")
    r = expect(200, call("POST", f"/api/invoices/{i2}/approve", fin, {}), "approve supplementary")["invoice"]
    cats = {c["category"]: c for c in r["categories"]}
    ok(cats["SERVICE"]["approved"] == 1500 and cats["TAX"]["approved"] == 270 and [x["status"] for x in r["revisions"]] == ["SUPERSEDED", "APPROVED"], "approved amounts grew by the difference")
    ok(sql(f"SELECT string_agg(amount::text, ',' ORDER BY approved_at, amount) FROM invoice_approved_amounts WHERE invoice_id = {i2} AND category = 'SERVICE'").stdout.strip() == "1000.00,500.00", "stored as two entries, nothing rewritten")

    # ---- accounts carried over from Dhaksha_Inventory -------------------------------------------
    import sqlite3, tempfile, base64
    tmp = tempfile.mkdtemp()
    k_old = keytool("register", "ravi")
    con = sqlite3.connect(os.path.join(tmp, "inventory.db"))
    con.execute("CREATE TABLE users(id INTEGER PRIMARY KEY, username TEXT, full_name TEXT, company TEXT, email TEXT, phone TEXT, role TEXT,"
                " status TEXT, public_key BLOB, created_at TEXT, approved INTEGER)")
    con.execute("INSERT INTO users VALUES (1,'ravi','Ravi','','ravi@example.com','', 'officer','active',?, '2026-01-01', 1)", (base64.b64decode(k_old["publicKey"]),))
    con.execute("INSERT INTO users VALUES (2,'nomap','No Map','','','', 'customer','active',?, '2026-01-01', 1)", (os.urandom(32),))
    con.commit(); con.close()
    with open(os.path.join(tmp, "map.csv"), "w") as f:
        f.write("username,party,code,roles\nravi,CHENNAI,,CHN_CRM_MANAGER\n")
    r = subprocess.run([A.server, "--db-host", A.pg_host, "--db-port", A.pg_port, "--db-name", A.db, "--db-user", "crm_e2e_api",
                        "--import-inventory-users", os.path.join(tmp, "inventory.db"), "--user-map", os.path.join(tmp, "map.csv")], capture_output=True, text=True, timeout=60)
    ok(r.returncode == 0 and "1 imported, 1 skipped" in r.stdout, f"inventory import: {r.stdout}")
    ravi = expect(200, login("ravi"), "carried-over user signs in with the same password")["token"]
    ok(expect(200, call("GET", "/api/me", ravi), "me")["user"]["roles"] == ["CHN_CRM_MANAGER"], "carried-over user has the mapped role")

    # ---- password reset through re-approval; blocking ---------------------------------------
    global PASSWORD
    old_password, PASSWORD = PASSWORD, "a-new-password-5678"
    k = keytool("register", "a_tech")
    expect(200, call("POST", "/api/auth/reset-request", body={"login": "a_tech", "publicKey": k["publicKey"], "proof": k["proof"]}), "reset request")
    r = login("a_tech")
    ok(r[0] == 403 and k["keyFingerprint"] in r[1]["error"], "new key waits for approval and shows its fingerprint")
    PASSWORD = old_password
    admin = expect(200, login("admin"), "admin login")["token"]
    tech = [u for u in expect(200, call("GET", "/api/users", admin), "users")["users"] if u["login"] == "a_tech"][0]
    pending = [key for key in tech["keys"] if key["approvedAt"] is None][0]
    ok(pending["fingerprint"] == k["keyFingerprint"], "administrator sees the same fingerprint")
    expect(200, call("POST", f"/api/users/{tech['userId']}/keys/{pending['keyId']}/approve", admin, {}), "approve new key")
    expect(401, login("a_tech"), "old password no longer works")
    expect(401, call("GET", "/api/me", a_tech), "old session ended")
    PASSWORD = "a-new-password-5678"
    expect(200, login("a_tech"), "new password works")
    PASSWORD = old_password
    expect(200, call("POST", f"/api/users/{tech['userId']}/status", admin, {"status": "BLOCKED"}), "block user")
    PASSWORD = "a-new-password-5678"
    expect(403, login("a_tech"), "blocked user cannot sign in")
    PASSWORD = old_password

    # ---- a dealer reports a crash (decision of 18 Dec 2026) ----------------------------------
    old = time.strftime("%Y-%m-%dT%H:%M:%S+05:30", time.localtime(time.time() - 20 * 86400))
    d_crash = expect(201, call("POST", "/api/crashes", a_admin, {"serialNo": "testsn0001", "crashAt": old, "description": "Reported by the dealer"}), "dealer reports a crash")["crash"]
    ok(d_crash["source"] == "DEALER" and d_crash["status"] == "REPORTED", "dealer report is marked as from the dealer")
    ok(d_crash["crashId"] in [x["crashId"] for x in expect(200, call("GET", "/api/crashes", a_admin), "list A")["crashes"]], "the reporting dealer sees its report")
    expect(404, call("GET", f"/api/crashes/{d_crash['crashId']}", b_admin), "another dealer cannot open it")
    ok(d_crash["crashId"] in [x["crashId"] for x in expect(200, call("GET", "/api/crashes", crm), "list CRM")["crashes"]], "Chennai sees the dealer's report")

    # ---- price list from the Excel workbook ------------------------------------------------------
    def workbook(rows):   # a minimal .xlsx with one sheet of text cells and a title line above the heading
        import io, zipfile, base64
        from xml.sax.saxutils import escape
        def col(i): return chr(ord("A") + i)
        body = "".join('<row r="%d">%s</row>' % (r + 1, "".join('<c r="%s%d" t="inlineStr"><is><t>%s</t></is></c>' % (col(i), r + 1, escape(str(v))) for i, v in enumerate(row)))
                       for r, row in enumerate(rows))
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("[Content_Types].xml", '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/><Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/></Types>')
            z.writestr("_rels/.rels", '<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="xl/workbook.xml"/></Relationships>')
            z.writestr("xl/workbook.xml", '<?xml version="1.0"?><workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"><sheets><sheet name="Spares Price List" sheetId="1" r:id="rId1"/></sheets></workbook>')
            z.writestr("xl/_rels/workbook.xml.rels", '<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet1.xml"/></Relationships>')
            z.writestr("xl/worksheets/sheet1.xml", '<?xml version="1.0"?><worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"><sheetData>%s</sheetData></worksheet>' % body)
        return base64.b64encode(buf.getvalue()).decode()
    head = ["HSN", "Material", "Material Description", "Delaer Price (DP)", "GST Rate", "GST amount", "Dealer Price (Incl. GST)", "Dealer margin (DM)",
            "Customer Basic price", "Customer Sale Price (Inc. GST)", "MRP (Exc. GST)", "Activity Reference", "hours", "S/Location"]
    sheet = [["Made-up price list for the test"], head,
             ["68151300", "T-9001", "Test top plate", "604.41", "0.18", "108.79", "713.2", "120.88", "725.29", "855.84", "725.29", "Top plate replacement", "2.5", "DSRV"],
             ["85261000", "9002.0", "Test sensor", "2,564", "18", "", "", "512.8", "3076.8", "3630.62", "3076.8", "Sensor replacement", "2", "DSRV"],
             ["", "T-9001", "Twice in the file", "10", "0.18", "", "", "2", "", "", "", "", "", ""],
             ["", "T-9003", "No price", "", "0.18", "", "", "", "", "", "", "", "", ""],
             ["", "T-9004", "=cmd formula text", "100", "0.05", "", "", "", "120", "", "", "", "", ""]]
    xlsx = workbook(sheet)
    expect(403, call("POST", "/api/price-lists/import", fin, {"xlsx": xlsx}), "finance cannot load a price list")
    expect(400, call("POST", "/api/price-lists/import", inv, {"xlsx": "bm90IGEgemlw"}), "a file that is not a workbook is refused")
    expect(400, call("POST", "/api/price-lists/import", inv, {"csv": "Material,Material Description\nA,B\n"}), "a sheet without prices is refused")
    lists_before = len(expect(200, call("GET", "/api/price-lists", inv), "price lists")["priceLists"])
    look = expect(200, call("POST", "/api/price-lists/import", inv, {"xlsx": xlsx, "fileName": "test.xlsx"}), "look at the Excel price list")
    ok(look["toLoad"] == 3 and look["skipped"] == 2 and look["newMaterials"] == 3 and look["loaded"] is False and look["sheet"] == "Spares Price List",
       "the look says what would be loaded: 3 rows, 2 skipped with a reason")
    ok(look["sample"][0]["customerPriceInclGst"] == 855.84 and look["sample"][1]["materialCode"] == "9002", "customer price worked out as in the workbook; code read as text")
    ok(len(call("GET", "/api/price-lists", inv)[1]["priceLists"]) == lists_before, "looking changes nothing")
    done = expect(201, call("POST", "/api/price-lists/import", inv, {"xlsx": xlsx, "fileName": "test.xlsx", "name": "Test list", "load": True}), "load the Excel price list")
    new_list = done["priceList"]["priceListId"]
    ok(done["priceList"]["status"] == "DRAFT" and done["loaded"] is True, "the loaded list is a draft")
    ok(not any(x["materialCode"] == "T-9001" for x in call("GET", "/api/prices", fin)[1]["prices"]), "a loaded draft is not in force")
    expect(200, call("POST", f"/api/price-lists/{new_list}/approve", inv), "approve the loaded list")
    prices = {x["materialCode"]: x for x in expect(200, call("GET", "/api/prices", fin), "prices after the load")["prices"]}
    ok(round(float(prices["T-9001"]["customerPriceInclGst"]), 2) == 855.84 and float(prices["9002"]["dealerPrice"]) == 2564 and float(prices["T-9004"]["dealerMarginPct"]) == 0.2,
       "loaded prices are in force: DM amount, 18 as a percentage and customer basic price all give the margin")
    ok(prices["T-9001"]["activityName"] == "Top plate replacement" and float(prices["T-9001"]["stdHours"]) == 2.5, "activity and hours are kept")
    ok("dealerPrice" not in {k for x in expect(200, call("GET", "/api/prices", customer), "customer prices after the load")["prices"] for k in x}, "customers still see no dealer price")
    again = expect(200, call("POST", "/api/price-lists/import", inv, {"csv": ",".join(head) + "\n,T-9001,Test top plate renamed,700,0.18,,,140,,,,,,\n"}), "look at a CSV price list")
    ok(again["toLoad"] == 1 and again["knownMaterials"] == 1 and again["newMaterials"] == 0, "a CSV export works too and known materials are recognised")

    # ---- masters from the Basic Details workbook --------------------------------------------------
    def workbook_sheets(sheets):   # {sheet name: rows}; numbers are written as numbers, the rest as text
        import io, zipfile, base64
        from xml.sax.saxutils import escape
        def col(i): return chr(ord("A") + i)
        def cell(i, r, v):
            if isinstance(v, (int, float)): return '<c r="%s%d"><v>%s</v></c>' % (col(i), r, v)
            return '<c r="%s%d" t="inlineStr"><is><t xml:space="preserve">%s</t></is></c>' % (col(i), r, escape(str(v)))
        names = list(sheets)
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("[Content_Types].xml", '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>%s</Types>'
                       % "".join('<Override PartName="/xl/worksheets/sheet%d.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>' % (n + 1) for n in range(len(names))))
            z.writestr("_rels/.rels", '<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="xl/workbook.xml"/></Relationships>')
            z.writestr("xl/workbook.xml", '<?xml version="1.0"?><workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"><sheets>%s</sheets></workbook>'
                       % "".join('<sheet name="%s" sheetId="%d" r:id="rId%d"/>' % (escape(name), n + 1, n + 1) for n, name in enumerate(names)))
            z.writestr("xl/_rels/workbook.xml.rels", '<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">%s</Relationships>'
                       % "".join('<Relationship Id="rId%d" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet%d.xml"/>' % (n + 1, n + 1) for n in range(len(names))))
            for n, name in enumerate(names):
                body = "".join('<row r="%d">%s</row>' % (r + 1, "".join(cell(i, r + 1, v) for i, v in enumerate(row))) for r, row in enumerate(sheets[name]))
                z.writestr("xl/worksheets/sheet%d.xml" % (n + 1), '<?xml version="1.0"?><worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"><sheetData>%s</sheetData></worksheet>' % body)
        return base64.b64encode(buf.getvalue()).decode()
    basic = workbook_sheets({
        "Model Types": [["Segment", "Model Type", "Model Name"], ["Agri", "TX1", "TEST-AGRI-X1"], ["Battery", "TX1", "22000 mAh"]],
        "SP Name": [["SP Code", "SP Name"], [54990001, "Test  Partner One "], [54990002, "Test Partner Two"], [54990003, "Test Partner Two"]],
        "Model Details ": [["UIN", "Serial Number", "Customer", "Customer Name", "Invoice Date", "Model", "Warranty Years", "Warranty Expiry", "Warranty Years", "Warranty Status"],
                           ["UT00AAAA1TC", "TESTX1P230001", "CIL DIDI", "Test Customer A", 46000, "TX1", 1, 46366, 1, "In Warranty"],
                           ["TESTX1P230002", "TESTX1P230002", "IFFCO", "Test Customer B", "15.03.2025", "TX2", 1, "16.03.2026", 1, "Out Of Warranty"],
                           ["UT00AAAA3TC", "TESTX1P230001", "CIL", "Test Customer A", 46000, "TX1", 1, 46366, 1, ""],
                           ["UT00AAAA1TC", "TESTX1P230004", "CIL", "Test Customer A", 46000, "TX1", 1, 46366, 1, ""],
                           ["", "TESTX1P230005", "CIL", "", 46000, "TX1", 1, 46366, 1, ""]],
        "Engineer Master": [["Engineer Name", "Engineer Code", "Engineer Type", "SP Name", "Engineer Type", "Pilot Licence", "Licence Category", "RPC No", "OEM Training", "OEM Training Status", "Date of Joining"],
                            ["Test Engineer One", 5990001, "DSC/ASC", "", "DSC", "Small/Medium", "Small", "XXXX1234", "Yes/No", "Yes", 45000],
                            ["Test Engineer Two", "H99001", "DSC/ASC", "Test Partner Two", "ASC", "Small/Medium", "Medium", "RPC-77", "Yes/No", "No", "01.02.2024"],
                            ["Test Engineer Three", "H99002", "DSC/ASC", "Nobody Known", "ASC", "", "", "", "", "", ""]]})
    expect(403, call("POST", "/api/masters/import", fin, {"xlsx": basic}), "finance cannot load masters")
    expect(400, call("POST", "/api/masters/import", admin, {"xlsx": xlsx}), "a workbook without the masters sheets is refused")
    counts = lambda: tuple(int(sql(f"SELECT count(*) FROM {t}").stdout.strip()) for t in ("dealers", "dealer_sap_codes", "customers", "drones", "engineers", "drone_models"))
    before_counts = counts()
    look = expect(200, call("POST", "/api/masters/import", admin, {"xlsx": basic, "fileName": "basic.xlsx"}), "look at the Basic Details workbook")
    ok(look["loaded"] is False and counts() == before_counts, "looking at the masters workbook changes nothing")
    ok(look["dealers"]["new"] == 2 and look["sapCodes"]["new"] == 3 and look["customers"]["new"] == 2 and look["drones"]["new"] == 2 and look["engineers"]["new"] == 2
       and look["models"]["new"] == 2 and look["models"]["skipped"] == 1,
       "the look counts 2 partners with 3 SP codes, 2 customers, 2 drones, 2 engineers, 2 models (one not in Model Types); the battery row is left out")
    reasons = " | ".join(x["reason"] for x in look["drones"]["skippedRows"])
    ok(look["drones"]["skipped"] == 3 and "twice" in reasons and "already used" in reasons and "no customer" in reasons, "drone rows are left out with the reason: serial twice, UIN used, no customer")
    ok(look["engineers"]["skipped"] == 1 and "not known" in look["engineers"]["skippedRows"][0]["reason"], "an engineer of an unknown partner is left out with the reason")
    done = expect(201, call("POST", "/api/masters/import", admin, {"xlsx": basic, "fileName": "basic.xlsx", "load": True}), "load the Basic Details workbook")
    after = counts()
    ok(tuple(a - b for a, b in zip(after, before_counts)) == (2, 3, 2, 2, 2, 2), "the masters are in the database")
    dealer_two = [d for d in expect(200, call("GET", "/api/dealers", admin), "dealers after the load")["dealers"] if d["legalName"] == "Test Partner Two"][0]
    ok(sorted(x["sapVendorCode"] for x in dealer_two["sapCodes"]) == ["54990002", "54990003"] and dealer_two["dealerCode"].startswith("DLR-"), "a partner with two SP codes is one dealer with both codes")
    dr = {d["serialNo"]: d for d in expect(200, call("GET", "/api/drones", admin), "drones after the load")["drones"]}
    ok(dr["TESTX1P230001"]["uin"] == "UT00AAAA1TC" and dr["TESTX1P230001"]["saleInvoiceDate"] == "2025-12-09" and dr["TESTX1P230001"]["customerType"] == "CIL_DIDI",
       "Excel day numbers become dates; UIN and customer type are kept")
    ok(dr["TESTX1P230002"]["uin"] in (None, "") and dr["TESTX1P230002"]["saleInvoiceDate"] == "2025-03-15" and dr["TESTX1P230002"]["modelCode"] == "TX2",
       "a UIN that repeats the serial is left empty; typed dates are read; an unknown model is added")
    again = expect(200, call("POST", "/api/masters/import", admin, {"xlsx": basic}), "look at the same workbook again")
    ok(all(again[k]["new"] == 0 for k in ("dealers", "sapCodes", "customers", "drones", "engineers", "models")) and again["drones"]["known"] == 2,
       "loading the same workbook again would add nothing")
    newer = workbook_sheets({"Model Details": [["UIN", "Serial Number", "Customer", "Customer Name", "Invoice Date", "Model", "Warranty Years", "Warranty Expiry"],
                                               ["UT00AAAA1TC", "TESTX1P230001", "CIL", "Test Customer B", 46010, "TX2", 2, 46741],
                                               ["", "TESTX1P230009", "RPTO", "Test Customer C", 46020, "TX1", 1, 46386]]})
    look = expect(200, call("POST", "/api/masters/import", admin, {"xlsx": newer}), "look at a newer workbook")
    ok(look["drones"]["changed"] == 1 and look["drones"]["new"] == 1 and look["customers"]["new"] == 1 and look["customers"]["changed"] == 1,
       "a newer workbook: one drone changed, one new, one customer new, one customer's kind changed")
    expect(201, call("POST", "/api/masters/import", admin, {"xlsx": newer, "load": True}), "load the newer workbook")
    d1 = [d for d in call("GET", "/api/drones", admin)[1]["drones"] if d["serialNo"] == "TESTX1P230001"][0]
    ok(d1["modelCode"] == "TX2" and d1["customerName"] == "Test Customer B" and float(d1["warrantyYears"]) == 2 and d1["uin"] == "UT00AAAA1TC" and d1["customerType"] == "CIL",
       "the known drone took model, customer and warranty from the newer workbook; its UIN stayed")
    ok(expect(200, call("POST", "/api/masters/import", admin, {"xlsx": newer}), "look again")["drones"]["changed"] == 0, "loading the newer workbook twice changes nothing more")

    # ---- pictures of materials -------------------------------------------------------------------
    import base64 as b64mod
    comp = expect(200, call("GET", "/api/components", admin), "components")["components"][0]
    def picture(cid):
        with urllib.request.urlopen(f"{BASE}/api/components/{cid}/image", timeout=30) as resp:
            return resp.headers.get("Content-Type"), resp.read()
    kind, data = picture(comp["componentId"])
    ok(kind == "image/svg+xml" and data.startswith(b"<svg") and comp["imageVersion"] == 0, "a material without a photo shows a drawn illustration")
    png = b64mod.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg==")
    expect(403, call("POST", f"/api/components/{comp['componentId']}/image", fin, {"image": b64mod.b64encode(png).decode()}), "finance cannot upload a picture")
    expect(400, call("POST", f"/api/components/{comp['componentId']}/image", admin, {"image": b64mod.b64encode(b"<script>alert(1)</script>").decode()}), "something that is not a picture is refused")
    up = expect(200, call("POST", f"/api/components/{comp['componentId']}/image", admin, {"image": b64mod.b64encode(png).decode()}), "upload a picture")
    kind, data = picture(comp["componentId"])
    ok(kind == "image/png" and data == png and up["imageVersion"] > 0, "the uploaded photo is shown, with a new version number")
    ok(any(x["imageVersion"] > 0 for x in call("GET", "/api/components", admin)[1]["components"]), "the list of materials carries the picture version")
    expect(200, call("DELETE", f"/api/components/{comp['componentId']}/image", admin), "remove the picture")
    ok(picture(comp["componentId"])[0] == "image/svg+xml", "after removal the illustration is back")


    # ---- the administrator sees prices and may load and approve a price list (Maris, 21 Dec 2026) --
    me = expect(200, call("GET", "/api/me", admin), "administrator's permissions")
    ok({"price.view_dealer", "price.manage"} <= set(me["user"]["permissions"] if "user" in me else me["permissions"]), "the super admin has price.view_dealer and price.manage")
    ok(len(expect(200, call("GET", "/api/prices", admin), "administrator sees prices")["prices"]) > 0, "the super admin sees the price list")
    expect(200, call("POST", "/api/price-lists/import", admin, {"xlsx": xlsx}), "the super admin may look at an Excel price list")
    ok(psql(A.db, "-f", os.path.join(ROOT, "database", "seed_roles.sql")).returncode == 0, "the roles file can be loaded again")

    # ---- the workbooks of the package (first batch), loaded without anybody signing in ------------
    import tempfile, shutil
    batch = tempfile.mkdtemp()
    shutil.copy(os.path.join(ROOT, "app", "tests", "sample_basic_details.xlsx"), os.path.join(batch, "basic-details.xlsx"))
    shutil.copy(os.path.join(ROOT, "app", "tests", "sample_price_list.xlsx"), os.path.join(batch, "price-list.xlsx"))
    def first_batch():
        return subprocess.run([A.server, "--db-host", A.pg_host, "--db-port", A.pg_port, "--db-name", A.db, "--db-user", "crm_e2e_api", "--load-first-batch", batch],
                              capture_output=True, text=True)
    run1 = first_batch()
    ok(run1.returncode == 0 and "12 drones" in run1.stdout and "40 materials with prices loaded and in force" in run1.stdout, "the package's workbooks load: 12 drones, 40 materials in force")
    in_force = {x["materialCode"] for x in expect(200, call("GET", "/api/prices", customer), "prices after the first batch")["prices"]}
    ok("91001" in in_force and len(in_force) == 40, "the package's price list is the one in force, also for a customer")
    lists_now = len(call("GET", "/api/price-lists", admin)[1]["priceLists"])
    run2 = first_batch()
    ok(run2.returncode == 0 and run2.stdout.count("already loaded") == 2 and len(call("GET", "/api/price-lists", admin)[1]["priceLists"]) == lists_now,
       "running it again loads nothing: each file is taken once")
    with open(os.path.join(batch, "price-list.xlsx"), "wb") as fh:   # a newer package brings a newer workbook
        fh.write(__import__("base64").b64decode(workbook([head, ["", "91001", "Sample Top plate (new price)", "100", "0.18", "", "", "20", "120", "141.6", "120", "", "", ""]])))
    run3 = first_batch()
    newest = {x["materialCode"]: x for x in call("GET", "/api/prices", fin)[1]["prices"]}
    ok(run3.returncode == 0 and "1 materials with prices loaded" in run3.stdout and float(newest["91001"]["dealerPrice"]) == 100 and len(newest) == 1,
       "a newer workbook in a newer package becomes the list in force")
    ok(sql("SELECT count(*) FROM audit_logs WHERE action = 'FIRST_BATCH'").stdout.strip() == "3", "each load of the package is in the audit trail")
    shutil.rmtree(batch)

    # ---- dashboard figures ------------------------------------------------------------------------
    board = expect(200, call("GET", "/api/dashboard", crm), "dashboard")
    ok(len(board["daily"]) == 14 and sum(d["reported"] for d in board["daily"]) >= 1 and board["kpi"]["drones"] >= 1 and "avgDaysToPayment" in board["kpi"],
       "the dashboard has 14 days of crashes and invoices and the key figures")
    mine = expect(200, call("GET", "/api/dashboard", a_admin), "a dealer's dashboard")
    ok(mine["kpi"]["openCrashes"] <= board["kpi"]["openCrashes"] and len(mine["daily"]) == 14, "a dealer's figures count only what the dealer may see")

    # ---- the inventory manager role is gone, also from a database made by an earlier version ----------
    ok("CHN_INVENTORY_MANAGER" not in [x["roleCode"] for x in expect(200, call("GET", "/api/roles", admin), "roles")["roles"]], "there is no inventory manager role")
    sql("INSERT INTO roles (role_code, scope, description) VALUES ('CHN_INVENTORY_MANAGER', 'CHENNAI', 'as an earlier version had it')")
    sql("INSERT INTO role_permissions VALUES ('CHN_INVENTORY_MANAGER', 'inventory.dispatch')")
    sql("INSERT INTO user_roles (user_id, role_code) SELECT user_id, 'CHN_INVENTORY_MANAGER' FROM users WHERE login IN ('admin', 'fin')")
    ok(psql(A.db, "-f", os.path.join(ROOT, "database", "updates.sql")).returncode == 0 and psql(A.db, "-f", os.path.join(ROOT, "database", "seed_roles.sql")).returncode == 0,
       "the update scripts run on such a database")
    ok(sql("SELECT count(*) FROM roles WHERE role_code = 'CHN_INVENTORY_MANAGER'").stdout.strip() == "0"
       and sql("SELECT count(*) FROM user_roles WHERE role_code = 'CHN_INVENTORY_MANAGER'").stdout.strip() == "0", "the update removes the role and takes it off the accounts")
    ok(sorted(expect(200, call("GET", "/api/me", fin), "finance after the update")["user"]["roles"]) == ["CHN_FINANCE_MANAGER"]
       and "SUPER_ADMIN" in call("GET", "/api/me", admin)[1]["user"]["roles"], "accounts keep their other roles")

    # ---- audit trail --------------------------------------------------------------------------
    audit = expect(200, call("GET", f"/api/audit?invoiceId={invoice_id}", admin), "audit")["audit"]
    ok(len(audit) > 20 and {"INVOICE_STATUS", "PAYMENT_PAYMENT", "PAYMENT_REVERSAL"} <= {a["action"] for a in audit}, "audit trail kept")
    expect(403, call("GET", "/api/audit", fin), "audit is for the super admin")
    ok(sql("DELETE FROM audit_logs", check=False).returncode != 0, "audit log cannot be deleted")
    print(f"OK: {checks} checks passed")


try:
    main()
finally:
    stop_server()
