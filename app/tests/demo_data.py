#!/usr/bin/env python3
"""Demo server with made-up data, for trying the app and for the user interface test.

Creates a fresh database, loads the schema, starts the CRM server and fills it through the API:
two dealers, two customers, three drones, four components with prices and stock, one crash that
is repaired and invoiced, one waiting for inspection, one just reported. Nothing here is real data.

  python3 app/tests/demo_data.py --build build/backend --pg-port 5432            (server keeps running)
  users: admin crm svc inv fin dealer tech acc farmer    password: test-password-1234
  python3 app/tests/demo_data.py ... --stop                                        (stops the demo server)
"""
import argparse, json, os, subprocess, sys, time, urllib.request, urllib.error, uuid
ap = argparse.ArgumentParser()
ap.add_argument("--build", required=True, help="folder with dhaksha_crm_server and crm_keytool")
ap.add_argument("--pg-host", default="127.0.0.1"); ap.add_argument("--pg-port", default="5432"); ap.add_argument("--pg-admin", default="postgres")
ap.add_argument("--db", default="crm_demo"); ap.add_argument("--port", default="8090"); ap.add_argument("--address", default="127.0.0.1")
ap.add_argument("--web-root", default="", help="folder with the browser version to publish (scripts/build_web.sh)")
ap.add_argument("--log", default="demo_server.log"); ap.add_argument("--stop", action="store_true"); ap.add_argument("--start-only", action="store_true", help="start the server on the existing demo database")
A = ap.parse_args()
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))); B = A.build
PG = ["-h", A.pg_host, "-p", A.pg_port, "-U", A.pg_admin]; DB = A.db; BASE = f"http://127.0.0.1:{A.port}"; PASSWORD = "test-password-1234"
def psql(db,*a):
    r=subprocess.run(["psql",*PG,"-d",db,"-v","ON_ERROR_STOP=1","-qAt",*a],capture_output=True,text=True)
    if r.returncode: sys.exit(r.stderr)
    return r
def sql(s): return psql(DB,"-c","SET search_path = crm, public; "+s)
def call(m,p,t=None,b=None):
    d=json.dumps(b).encode() if b is not None else None
    q=urllib.request.Request(BASE+p,data=d,method=m)
    if t: q.add_header("Authorization","Bearer "+t)
    if d is not None: q.add_header("Content-Type","application/json")
    try:
        with urllib.request.urlopen(q,timeout=30) as r: return r.status,json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e: return e.code,json.loads(e.read() or b"{}")
def X(r,w=""):
    if r[0]>=300: sys.exit(f"{w}: {r}")
    return r[1]
def kt(*a): return json.loads(subprocess.run([B+"/crm_keytool",*a],capture_output=True,text=True,env=dict(os.environ,CRM_KEYTOOL_PASSWORD=PASSWORD),check=True).stdout)
def register(l,full,**f):
    k=kt("register",l); return call("POST","/api/register",b=dict(login=l,fullName=full,publicKey=k["publicKey"],proof=k["proof"],**f))
def login(n):
    ch=X(call("POST","/api/auth/challenge",b={"login":n})); return X(call("POST","/api/auth/login",b={"challengeId":ch["challengeId"],"signature":kt("login",n,ch["nonce"])["signature"]}))["token"]
def start():
    subprocess.Popen([B+"/dhaksha_crm_server","--port",A.port,"--address",A.address,"--db-host",A.pg_host,"--db-port",A.pg_port,"--db-name",DB,"--db-user","crm_demo_api","--auth-rate-limit","100000"]+(["--web-root",A.web_root] if A.web_root else []),
        env=dict(os.environ,CRM_SETUP_CODE="demo-setup"),stdout=open(A.log,"a"),stderr=subprocess.STDOUT,start_new_session=True)
    for _ in range(100):
        try:
            if call("GET","/api/health")[0]==200: return
        except OSError: time.sleep(.1)
    sys.exit("the demo server did not start, see "+A.log)
subprocess.run(["pkill","-f",f"dhaksha_crm_server --port {A.port} "]); time.sleep(.5)
if A.stop: sys.exit(0)
if A.start_only: start(); sys.exit(0)
psql("postgres","-c",f"DROP DATABASE IF EXISTS {DB}"); psql("postgres","-c",f"CREATE DATABASE {DB}")
if psql("postgres","-c","SELECT 1 FROM pg_roles WHERE rolname='crm_demo_api'").stdout.strip()!="1": psql("postgres","-c","CREATE ROLE crm_demo_api LOGIN")
for f in ("schema.sql","seed_roles.sql"): psql(DB,"-f",f"{ROOT}/database/{f}")
psql(DB,"-v","api_role=crm_demo_api","-f",f"{ROOT}/database/api_role.sql")
start()
X(register("admin","Demo Admin",setupCode="demo-setup")); admin=login("admin")
def mk(n,full,roles,**f):
    uid=X(register(n,full,**f),n)["userId"]; X(call("POST",f"/api/users/{uid}/approve",admin,{"roles":roles})); return login(n)
crm=mk("crm","Priya (CRM)",["CHN_CRM_MANAGER"],party="CHENNAI"); svc=mk("svc","Senthil (Service)",["CHN_SERVICE_MANAGER"],party="CHENNAI")
inv=mk("inv","Ravi (Stores)",["CHN_INVENTORY_MANAGER"],party="CHENNAI"); fin=mk("fin","Meena (Finance)",["CHN_FINANCE_MANAGER"],party="CHENNAI")
da=X(call("POST","/api/dealers",admin,{"legalName":"Demo Agro Services","contactPerson":"Kumar","mobile":"9000000001"}))["dealer"]
db_=X(call("POST","/api/dealers",admin,{"legalName":"Sample Drone Care"}))["dealer"]
for c in ("90000001","90000002"): X(call("POST",f"/api/dealers/{da['dealerId']}/sap-codes",admin,{"sapVendorCode":c}))
X(call("POST",f"/api/dealers/{db_['dealerId']}/sap-codes",admin,{"sapVendorCode":"90000003"}))
cu=X(call("POST","/api/customers",admin,{"name":"Demo Farmer Producer Co","customerType":"OTHER"}))["customer"]
cu2=X(call("POST","/api/customers",admin,{"name":"Sample Agri Works","customerType":"OTHER"}))["customer"]
X(call("POST","/api/models",admin,{"modelCode":"T10","modelName":"DEMO-10","segment":"Agri"}))
today=time.strftime("%Y-%m-%d")
dr=X(call("POST","/api/drones",admin,{"serialNo":"DEMO0001","uin":"UADEMO0001","modelCode":"T10","customerId":cu["customerId"],"saleInvoiceDate":today}))["drone"]
X(call("POST","/api/drones",admin,{"serialNo":"DEMO0002","modelCode":"T10","customerId":cu2["customerId"],"saleInvoiceDate":"2020-01-01"}))
X(call("POST","/api/drones",admin,{"serialNo":"DEMO0003","uin":"UADEMO0003","modelCode":"T10","customerId":cu["customerId"],"saleInvoiceDate":today}))
comps=[]
for code,desc,dp,gst in (("D-100","Top plate",1000,0.18),("D-200","Arm assembly",500,0.05),("D-300","Propeller 30 inch",250,0.18),("D-400","Landing gear",800,0.18)):
    comps.append(X(call("POST","/api/components",admin,{"materialCode":code,"description":desc,"hsnCode":"88079000"}))["component"]["componentId"])
whc=X(call("POST","/api/warehouses",admin,{"warehouseCode":"CHN-1","owner":"CHENNAI","name":"Chennai stores"}))["warehouse"]["warehouseId"]
wha=X(call("POST","/api/warehouses",admin,{"warehouseCode":"A-1","owner":"DEALER","dealerId":da["dealerId"],"name":"Demo Agro store"}))["warehouse"]["warehouseId"]
X(call("POST","/api/warehouses",admin,{"warehouseCode":"B-1","owner":"DEALER","dealerId":db_["dealerId"],"name":"Sample store"}))
sql("INSERT INTO price_lists (name, effective_from) VALUES ('Demo list', current_date - 30);"+"".join(
    f"INSERT INTO component_prices (price_list_id, component_id, procurement_cost, dealer_price, gst_rate, dealer_margin_pct) VALUES (1,{c},{p*0.7},{p},{g},0.20);" for c,(_,_,p,g) in zip(comps,(("",0,1000,0.18),("",0,500,0.05),("",0,250,0.18),("",0,800,0.18)))))
X(call("POST","/api/price-lists/1/approve",inv,{}))
dadmin=mk("dealer","Kumar (Dealer admin)",["DEALER_ADMIN"],party="DEALER",dealerCode=da["dealerCode"])
tech=mk("tech","Arun (Technician)",["DEALER_TECHNICIAN"],party="DEALER",dealerCode=da["dealerCode"])
acc=mk("acc","Latha (Accounts)",["DEALER_ACCOUNTS"],party="DEALER",dealerCode=da["dealerCode"])
farmer=mk("farmer","Demo Farmer",["CUSTOMER"],party="CUSTOMER",customerCode=cu["customerCode"])
X(register("newuser","New Technician",party="DEALER",dealerCode=da["dealerCode"]))
for c,q in zip(comps,(10,20,40,6)): X(call("POST","/api/inventory/transactions",inv,{"type":"OPENING","warehouseId":whc,"componentId":c,"qty":q}))
X(call("POST","/api/inventory/transactions",inv,{"type":"OPENING","warehouseId":wha,"componentId":comps[1],"qty":2,"ownership":"DEALER_OWNED"}))
now=time.strftime("%Y-%m-%dT%H:%M:%S+05:30",time.localtime(time.time()-3600))
# crash 1: full flow up to a submitted invoice
c1=X(call("POST","/api/crashes",farmer,{"serialNo":"DEMO0001","crashAt":now,"description":"Hit a tree while spraying","pilotName":"Demo Pilot","district":"Erode","state":"Tamil Nadu"}))["crash"]["crashId"]
X(call("POST",f"/api/crashes/{c1}/status",crm,{"to":"ACKNOWLEDGED"})); X(call("POST",f"/api/crashes/{c1}/assign",crm,{"dealerId":da["dealerId"],"reason":"nearest"}))
X(call("POST",f"/api/crashes/{c1}/inspection",tech,{"findings":"Top plate cracked","items":[{"componentId":comps[0],"action":"REPLACE","qty":1}],"submit":True}))
X(call("POST",f"/api/crashes/{c1}/repair-decision",crm,{"approve":True}))
X(call("POST",f"/api/crashes/{c1}/status",tech,{"to":"PARTS_REQUESTED"}))
pr=X(call("POST","/api/parts-requests",dadmin,{"crashId":c1,"lines":[{"componentId":comps[0],"qty":2}],"submit":True}))["partsRequest"]["partsRequestId"]
X(call("POST",f"/api/parts-requests/{pr}/decision",inv,{"approve":True}))
tr=X(call("POST","/api/transfers",inv,{"partsRequestId":pr,"fromWarehouseId":whc,"toWarehouseId":wha,"toOwnership":"CONSIGNMENT","lines":[{"componentId":comps[0],"qty":2}],"courier":"Demo courier"}))["transfer"]["transferId"]
X(call("POST",f"/api/transfers/{tr}/receive",tech,{}))
for to in ("PARTS_AVAILABLE","REPAIR_IN_PROGRESS"): X(call("POST",f"/api/crashes/{c1}/status",tech,{"to":to}))
r=X(call("POST",f"/api/crashes/{c1}/parts",tech,{"componentId":comps[0],"qty":1,"warehouseId":wha,"ownership":"CONSIGNMENT","action":"CONSUME"})); i1=r["invoiceId"]
X(call("PUT",f"/api/invoices/{i1}",acc,{"sapVendorCode":"90000002","dealerInvoiceRef":"A/26/001"}))
X(call("POST",f"/api/invoices/{i1}/service-charges",acc,{"chargeType":"REPAIR","amount":2000,"gstRate":0.18,"note":"Top plate replacement"}))
X(call("POST",f"/api/invoices/{i1}/allowances",acc,{"category":"TRAVEL","amount":500,"km":60})); X(call("POST",f"/api/invoices/{i1}/allowances",acc,{"category":"FOOD","amount":300}))
for to in ("REPAIR_COMPLETED","CUSTOMER_HANDOVER","QC_PENDING"): X(call("POST",f"/api/crashes/{c1}/status",tech,{"to":to}))
X(call("POST",f"/api/invoices/{i1}/submit",acc,{}))
# crash 2: assigned, waiting for inspection; crash 3: just reported
c2=X(call("POST","/api/crashes",crm,{"serialNo":"DEMO0003","crashAt":now,"description":"Hard landing, arm bent","district":"Salem","state":"Tamil Nadu"}))["crash"]["crashId"]
X(call("POST",f"/api/crashes/{c2}/status",crm,{"to":"ACKNOWLEDGED"})); X(call("POST",f"/api/crashes/{c2}/assign",crm,{"dealerId":da["dealerId"]}))
X(call("POST","/api/crashes",crm,{"serialNo":"DEMO0002","crashAt":now,"description":"Motor stopped in flight"}))
X(call("POST","/api/parts-requests",dadmin,{"lines":[{"componentId":comps[2],"qty":4}],"submit":True}))
# a request whose parts the dealer bought and Chennai has dispatched: ready for the super admin to raise the parts invoice
X(call("PUT","/api/company",admin,{"legalName":"Demo Drones Pvt Ltd","address":"1 Demo Road, Chennai 600001","gstin":"33AAAAA0000A1Z5","phone":"044-0000000",
                                  "bankName":"Demo Bank","bankAccount":"0001112223","bankIfsc":"DEMO0000001","invoiceNote":"Made-up data for testing."}))
X(call("PUT",f"/api/dealers/{da['dealerId']}",admin,{"gstin":"33BBBBB1111B1Z6","address":"2 Dealer Street, Erode 638001"}))
pr3=X(call("POST","/api/parts-requests",dadmin,{"lines":[{"componentId":comps[1],"qty":3}],"submit":True}))["partsRequest"]["partsRequestId"]
X(call("POST",f"/api/parts-requests/{pr3}/decision",inv,{"approve":True}))
X(call("POST","/api/transfers",inv,{"partsRequestId":pr3,"fromWarehouseId":whc,"toWarehouseId":wha,"toOwnership":"DEALER_OWNED","lines":[{"componentId":comps[1],"qty":3}],"courier":"Demo courier"}))
print("demo server ready on", BASE, "- users: admin crm svc inv fin dealer tech acc farmer, password:", PASSWORD)
