# A pending port operation owns no guest references. Keep the invoke and its
# arguments on the caller's stack until that thread polls the completed job.
adapt_builtin(midp/nj_lib_io
    [=[#include "nj_midp.h"]=] [=[#include "nj_midp.h"
#include "runtime.h"]=]
    "ret->r = nj_bt_listen(vm, u);" [=[ret->r = nj_bt_listen(vm, u);
            if (((Runtime *)vm->port->ud)->bt_pending) return NJ_OK;]=]
    "ret->r = nj_bt_connect(vm, u);" [=[ret->r = nj_bt_connect(vm, u);
        if (((Runtime *)vm->port->ud)->bt_pending) return NJ_OK;]=])

adapt_builtin(midp/nj_lib_bt
    [=[#include "nj_midp.h"]=] [=[#include "nj_midp.h"
#include "android_bluetooth.h"]=]
    # A search matches all advertised protocol and game UUIDs (PES uses both).
    [=[uuid_set(vm, NJ_THIS(args), 0, (nj_u8)NJ_ARG_LONG(args, 0));]=]
    [=[nj_u8 id = (nj_u8)NJ_ARG_LONG(args, 0);
    if (id > 0xffffffffu) return nj_throw(vm, "java/lang/IllegalArgumentException", "Invalid short UUID");
    uuid_set(vm, NJ_THIS(args), (id << 32) | 0x1000u, 0x800000805F9B34FBull);]=]
    [=[F_JUUID, "Ljavax/bluetooth/UUID;"]=] [=[F_JUUID, "[Ljavax/bluetooth/UUID;"]=]
    [=[F_JUUID,   "Ljavax/bluetooth/UUID;"]=] [=[F_JUUID,   "[Ljavax/bluetooth/UUID;"]=]
    "nj_array_get_ref(uuids, 0)" "uuids"
    "    nj_u1 uuid[16];" ""
    [=[    if (ru) uuid_bytes(vm, ru, uuid);
    else memset(uuid, 0, sizeof uuid);]=] ""
    "1 /* INQUIRY_TERMINATED */" "5 /* INQUIRY_TERMINATED */"
    "2 /* INQUIRY_ERROR */" "7 /* INQUIRY_ERROR */"
    [=["INQUIRY_TERMINATED", 1]=] [=["INQUIRY_TERMINATED", 5]=]
    [=["INQUIRY_ERROR",     2]=] [=["INQUIRY_ERROR",     7]=]
    # Room discovery returns one snapshot, on the VM's normal listener pump.
    "if (!p || !p->bt_inquiry)" "if (!p || !p->bt_local)"
    "if (!p || !p->bt_services)" "if (!p || !p->bt_local)"
    "n = p->bt_inquiry(p->ud, devs, BT_MAX_DEVICES, left);"
    [=[n = android_bt_search(p->ud, job, devs, NULL, BT_MAX_DEVICES, NULL, NULL);
    if (n == BT_PENDING) return;]=]
    "if (n > fired) bset_int(vm, job, NJ_C_JOB, F_JFIRED, \"I\", n);"
    [=[if (!bget_int(vm, job, NJ_C_JOB, F_JDONE, "Z")) {
            bset_int(vm, job, NJ_C_JOB, F_JDONE, "Z", 1);
            bt_call_completed(vm, listener, job, "inquiryCompleted", 0);
        }]=]
    "n = p->bt_services(p->ud, addr, ru ? uuid : NULL, svcs, BT_MAX_SERVICES);"
    [=[n = android_bt_search(p->ud, job, NULL, svcs, BT_MAX_SERVICES, addr, ru);
    if (n == BT_PENDING) return;
    if (n == 0) {
        bset_int(vm, job, NJ_C_JOB, F_JDONE, "Z", 1);
        bt_call_completed(vm, listener, job, "serviceSearchCompleted", 4);
        return;
    }]=]
    [=[if (bget_int(vm, job, NJ_C_JOB, F_JDONE, "Z"))
            bt_jobs_remove(vm, vec, i);]=]
    [=[if (bget_int(vm, job, NJ_C_JOB, F_JDONE, "Z")) {
            android_bt_cancel(vm->port->ud, job);
            bt_jobs_remove(vm, vec, i);
        }]=]
    [=[ret->i = 0x9E8B00;   /* NOT_DISCOVERABLE */]=] "ret->i = l.discoverable;"
    [=[(bget_int(vm, NJ_THIS(args), NJ_C_DEVCLASS, F_DVAL, "I") >> 8) & 0x1F]=]
    [=[bget_int(vm, NJ_THIS(args), NJ_C_DEVCLASS, F_DVAL, "I") & 0x1F00]=]
    [=[(bget_int(vm, NJ_THIS(args), NJ_C_DEVCLASS, F_DVAL, "I") >> 2) & 0x3F]=]
    [=[bget_int(vm, NJ_THIS(args), NJ_C_DEVCLASS, F_DVAL, "I") & 0xFC]=]
    # One port call per attempt. A zero-length L2CAP packet is still a packet.
    [=[    nj_u4 start = nj_now_ms(vm);
    if (h == 0 || !p || !p->bt_accept) return NULL;
    for (;;) {
        void *peer = p->bt_accept(p->ud, (void *)(intptr_t)h, 250);
        if (peer) return peer;
        /*
         * The budget is real time, not a count of pauses.  The call above may
         * itself have waited its own 250 ms, so a loop that only added up the
         * sleeps below would let a 30-second accept run for minutes - which is
         * what a MIDlet stuck in acceptAndOpen() looks like.
         */
        if ((nj_u4)(nj_now_ms(vm) - start) >= cap_ms) return NULL;
        if (p->sleep_ms) p->sleep_ms(p->ud, 10);
        else if (p->idle) p->idle(p->ud);
    }]=] [=[    if (h == 0 || !p || !p->bt_accept) return NULL;
    return p->bt_accept(p->ud, (void *)(intptr_t)h, 0);]=]
    [=[if (!peer)
        return bt_io_fail(vm, "no Bluetooth peer connected");]=]
    [=[if (((Runtime *)p->ud)->bt_pending) return NJ_OK;
    if (!peer) return bt_io_fail(vm, "no Bluetooth peer connected");]=]
    [=[    nj_u4 start = nj_now_ms(vm);
    *eof = 0;
    if (bt_x_closed(vm, cls, conn) || bt_x_handle(vm, cls, conn) == 0)
        return -2;
    if (!p || !p->bt_read)
        return -2;
    /* A port that cannot wait answers 0 immediately; the runtime keeps asking
     * until the caller's own patience - the same budget - runs out.  The clock
     * is the VM's, because the call below may itself have waited 250 ms. */
    for (;;) {
        int n = p->bt_read(p->ud, (void *)(intptr_t)bt_x_handle(vm, cls, conn),
                           buf, len, budget_ms > 250 ? 250 : budget_ms);
        if (n > 0) return n;
        if (n < 0) { *eof = 1; return -1; }
        if ((nj_u4)(nj_now_ms(vm) - start) >= budget_ms) return 0;
        if (p->sleep_ms) p->sleep_ms(p->ud, 10);
        else if (p->idle) p->idle(p->ud);
    }]=] [=[    nj_s8 handle = bt_x_handle(vm, cls, conn);
    if (!p || !p->bt_read || !handle || bt_x_closed(vm, cls, conn)) {
        bt_io_fail(vm, "Bluetooth connection closed");
        return -2;
    }
    int n = p->bt_read(p->ud, (void *)(intptr_t)handle, buf, len, 0);
    *eof = n < 0;
    return n;]=]
    # A stream skip may return a short count. Never replay a consumed chunk.
    "while (got < want)" "if (got < want)"
    [=[        if (n <= 0) break;
        got += n;]=] [=[        if (n == -2) return NJ_ERR;
        if (n > 0) got = n;]=]
    [=[/* There is no way to ask a radio how much is waiting without reading it,
     * and answering "0" is what the specification allows: a caller that wants
     * bytes reads them. */
    ret->i = 0;]=]
    [=[nj_ref c = bt_stream_conn(vm, NJ_THIS(args));
    if (!c) return bt_io_fail(vm, "the stream is not open");
    ret->i = android_bt_available(vm->port->ud, bt_x_handle(vm, NJ_C_BTSTREAM, c));
    if (ret->i < 0) return bt_io_fail(vm, "Bluetooth stream closed");]=]
    "ret->i = n < 0 ? -1 : n;"
    [=[if (n < 0) return bt_io_fail(vm, "Bluetooth receive failed");
    ret->i = n;]=]
    "ret->i = 0;   /* a radio cannot be asked without reading it */"
    [=[ret->i = android_bt_available(vm->port->ud, bt_x_handle(vm, NJ_C_BTL2, NJ_THIS(args)));
    if (ret->i < 0) return bt_io_fail(vm, "Bluetooth channel closed");]=]
    "ret->i = 672;   /* L2CAPConnection.DEFAULT_MTU */"
    [=[ret->i = android_bt_mtu(vm->port->ud, bt_x_handle(vm, NJ_C_BTL2, NJ_THIS(args)), 1);
    if (ret->i < 0) return bt_io_fail(vm, "Bluetooth channel closed");]=]
    "ret->i = 672;"
    [=[ret->i = android_bt_mtu(vm->port->ud, bt_x_handle(vm, NJ_C_BTL2, NJ_THIS(args)), 0);
    if (ret->i < 0) return bt_io_fail(vm, "Bluetooth channel closed");]=])
