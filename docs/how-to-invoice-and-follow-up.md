# How to: from a crash to a paid invoice, and how to follow it up

Written from the screens as they are built. Every step is one person's turn; the crash page and the
invoice page show a **Next step** card with only the buttons that person may press at that moment.

## Before the first crash (once)

1. **Administrator**: Masters, Load Excel with the *Basic Details* workbook (drones, customers, service
   partners, engineers), and Masters, Price lists, Load Excel with the *Customer Price* workbook, then Approve.
2. **Administrator**: Users. Approve each person's account against their key fingerprint and give the role.
   A dealer needs at least a *Dealer admin*, a *Dealer technician* and a *Dealer accounts* person
   (one person can hold all three).
3. **Super admin**: Stock. The dealer's store needs the parts before they can be used on a repair
   (Parts requests, Dispatches, receipt at the dealer).

## The crash (who does what)

| Step | Who | Where | Result |
|---|---|---|---|
| 1 | Customer, dealer or Chennai CRM | Report a crash: drone serial or UIN, date and time, what happened | Crash number, status *Reported* |
| 2 | Chennai CRM manager | Crash page: **Acknowledge**, then assign the dealer | *Dealer assigned* |
| 3 | Dealer technician | Crash page: the inspection (condition, cause, findings, parts needed), then **Send the assessment** | *Assessment submitted* |
| 4 | Chennai CRM or service manager | Crash page: **Approve the repair** (or **Reject the repair**) | *Repair approved* |
| 5 | Dealer technician | **Start the repair**; **Add a part** for each part from the dealer's stock (**Ask Chennai for parts** if the store has none); **Mark as fitted** when each part is on the drone; **Repair completed**, **Handed over to the customer**, **Send for QC** | *QC pending* |

Adding the first part creates the **draft invoice** for the crash by itself, priced from the approved price list.
A repair without parts gets its invoice with **Start the invoice** on the crash page.

## The invoice (dealer accounts)

Open Invoices and the draft of the crash.

1. **SAP code and invoice number**: pick the dealer's SAP vendor code (a dealer can have several) and
   type the dealer's own invoice number.
2. **Parts** are already there, one line per part used. They cannot be typed in: they come from the repair.
3. **Add a service charge**: kind (inspection, repair, labour ...), what was done, amount, GST.
4. **Add travel, food, stay, other**: kind, quantity (for example kilometres), amount.
5. Check **Amounts**: the *Claimed* column is what you ask for.
6. **Submit to Dhaksha**. This needs the repair completed and every part marked as fitted. From now the invoice is
   **locked** (V1) and the **15-day clock** starts. It never pauses.

If Chennai asks (**Ask the dealer**), the dealer either answers without changing or uses **Change the invoice (new revision)** (V2): the lines are copied, corrected and
submitted again. Nothing already submitted is overwritten. Work that comes up after approval goes into **Extra work (supplementary revision)**. The clock keeps running from the first submission.

## Verification, approval, payment (Chennai)

| Step | Who | Where | Result |
|---|---|---|---|
| 1 | Service manager | Invoice: **Take up for verification**, then **Technically verified** (check against the repair); on the crash: **QC passed: close** | *Verified*; crash *Closed* |
| 2 | Finance manager | Invoice: **Approve**. Line by line: approve, reduce or reject, with a remark | *Approved*; each category has an approved amount |
| 3 | Finance manager | Invoice: **Payment started (FARMS / PO)**, then **Record a payment** per category (parts, service, travel ...) with UTR, FARMS and PO reference | *Partly paid*, then *Fully paid* when every category is settled |
| 4 | Finance manager | A wrong payment is not edited: **Reverse a payment** records a reversal beside it | Invoice goes back to *Partly paid* until settled |

The dealer sees approved and paid amounts on the same invoice page. The customer sees the crash and its status,
never the invoice or dealer prices.

## The parts invoice (Dhaksha bills the dealer for parts)

This is the other direction: parts the dealer **buys** from Dhaksha on a parts request.

1. **Once, super admin**: Parts invoices, **Company details**: Dhaksha's name, address, GSTIN, bank. They are printed on every invoice.
2. **Dealer**: Parts requests, New request, send to Chennai.
3. **Super admin**: **Approve** (or **Reject**), then **Dispatch**. The dispatch offers *The dealer receives it as: Dealer owned*,
   which is what a dealer buys and what gets invoiced. Parts sent as *Consignment* stay Dhaksha's and are not invoiced.
4. **Super admin**: on the request, **Raise invoice**. The dialog shows each part at dealer price with GST and the total, and asks
   for the dealer's GSTIN and address if they are missing. The invoice gets its number (DPI-2026-00001) and is not edited afterwards.
5. **Super admin or dealer**: open the invoice, **Print or save the tax invoice**, and send it.
6. **Super admin**: **Record a payment** when the dealer pays (UTR, date). A wrong entry is reversed, never edited.
   An invoice on which nothing is paid can be cancelled with a reason; its parts can then be invoiced again.

The dealer sees its own parts invoices under Parts invoices; Chennai finance, inventory and management can read all of them.

## Follow-up: the hard part

The target is payment within **15 days of first submission**. The day count is on every invoice:

| Colour | Days since submission | What to do |
|---|---|---|
| Green | days 0 to 5 | nothing special |
| Green (watch) | days 6 to 10 | whoever holds the invoice should act now |
| Yellow | days 11 and 12 | chase the person whose turn it is |
| Yellow (urgent) | days 13 to 15 | escalate inside Chennai |
| Red | from day 16 | breached; it is recorded and stays visible |

Where to look every morning:

- **Dashboard, "Open invoices by day count"**: tap a colour to get exactly those invoices.
- **Invoices list**: the status tells whose turn it is. *Submitted* = service manager must verify.
  *Verified* = finance must approve. *Approved* or *Partly paid* = finance must pay.
  *Draft* with a completed repair = the dealer has not submitted yet (the clock has not even started).
- **Dashboard, "Approved and not yet paid, by dealer"**: the money still owed, per dealer.
- **Notifications**: each person is told when something waits for them and when a day limit is crossed.
- **Export** on the Invoices list gives the same rows as a file for a review meeting.

What usually holds an invoice up, and the answer in the CRM:

| Hold-up | Answer |
|---|---|
| Dealer does not submit | Draft invoices with a completed repair are visible to Chennai; call the dealer. Submit is refused until every part is marked as fitted |
| Travel or service amount disputed | Finance approves the undisputed lines and reduces or rejects the rest with a remark; the dealer answers with a new revision. Parts are not held back by a travel dispute |
| Wrong SAP code or invoice number | Dealer corrects it in a new revision |
| Payment made but not recorded | Record it with the UTR; the invoice stays open until every category is settled |
| Nobody notices day 15 | The day-16 escalation is recorded, but the role it should notify (senior management) does not exist yet: create that role's person, or check the Red tile daily |

Every step above is written to the audit trail with who and when; the administrator can read it.
