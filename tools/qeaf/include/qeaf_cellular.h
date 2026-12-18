/* qeaf_cellular.h - mobile-network model for QEAF apps.
 *
 * The 3GPP carrier lab guide (https://3gpp.cyyself.name/) builds a private
 * cellular network from ordinary phones and open-source servers: SIM/eSIM,
 * IMS for Wi-Fi Calling, an EPC/5GC core, an LTE base station and VoLTE.
 * A QEN module cannot drive a modem or a base station, so this library ports
 * the portable app-side model:
 *
 *   - PLMN (MCC/MNC) formatting, parsing and the 3GPP ePDG FQDN;
 *   - SIM/eSIM state and profile activation codes (LPA:1$...);
 *   - registration state machine (home/roaming/denied/emergency);
 *   - RAT catalogue (GSM/UMTS/LTE/NR) and signal bars from RSRP;
 *   - packet data (APN list, attach/detach), IMS/VoWiFi registration;
 *   - call and SMS state, handover between LTE and Wi-Fi Calling;
 *   - airplane mode and the counters a settings screen shows.
 *
 * WHAT THIS IS NOT: ABI v9 has no modem, SIM or audio service. The header
 * models the behaviour; a future OS modem service can drive the same struct.
 * Never store or log a SIM's Ki/OPc secrets: the model only keeps public
 * identifiers (ICCID, PLMN, profile name).
 *
 * Header-only C11, freestanding: no libc, no allocation, no host calls.
 */
#ifndef VQEAF_QEAF_CELLULAR_H
#define VQEAF_QEAF_CELLULAR_H

#include <stddef.h>
#include <stdint.h>

#define QEAF_CELL_MAX_APN 8
#define QEAF_CELL_MAX_PROFILES 4
#define QEAF_CELL_TEXT 64
#define QEAF_CELL_ICCID 24
#define QEAF_CELL_FQDN 96

/* MCC/MNC of the carrier-lab test network: 001/01 is reserved for tests. */
#define QEAF_CELL_TEST_MCC 1u
#define QEAF_CELL_TEST_MNC 1u

/* ---- PLMN -------------------------------------------------------------- */
typedef struct {
    uint16_t mcc;        /* 1 = "001" */
    uint16_t mnc;        /* 1 = "01" or "001" */
    uint8_t mnc_digits;   /* 2 or 3 */
} qeaf_cell_plmn_t;

/* ---- radio access technology ------------------------------------------- */
#define QEAF_CELL_RAT_NONE 0u
#define QEAF_CELL_RAT_GSM 1u
#define QEAF_CELL_RAT_UMTS 2u
#define QEAF_CELL_RAT_LTE 3u
#define QEAF_CELL_RAT_NR 4u

/* ---- registration ------------------------------------------------------ */
#define QEAF_CELL_REG_DEREGISTERED 0u
#define QEAF_CELL_REG_SEARCHING 1u
#define QEAF_CELL_REG_HOME 2u
#define QEAF_CELL_REG_ROAMING 3u
#define QEAF_CELL_REG_DENIED 4u
#define QEAF_CELL_REG_EMERGENCY 5u

/* ---- SIM / eSIM -------------------------------------------------------- */
#define QEAF_CELL_SIM_ABSENT 0u
#define QEAF_CELL_SIM_PIN_REQUIRED 1u
#define QEAF_CELL_SIM_PUK_REQUIRED 2u
#define QEAF_CELL_SIM_READY 3u
#define QEAF_CELL_SIM_BLOCKED 4u

#define QEAF_CELL_PROFILE_EMPTY 0u
#define QEAF_CELL_PROFILE_DISABLED 1u
#define QEAF_CELL_PROFILE_ENABLED 2u
#define QEAF_CELL_PROFILE_DOWNLOADING 3u

/* ---- packet data ------------------------------------------------------- */
#define QEAF_CELL_DATA_DISCONNECTED 0u
#define QEAF_CELL_DATA_CONNECTING 1u
#define QEAF_CELL_DATA_CONNECTED 2u
#define QEAF_CELL_DATA_SUSPENDED 3u

/* ---- IMS, calls -------------------------------------------------------- */
#define QEAF_CELL_IMS_DOWN 0u
#define QEAF_CELL_IMS_REGISTERING 1u
#define QEAF_CELL_IMS_REGISTERED 2u

#define QEAF_CELL_CALL_IDLE 0u
#define QEAF_CELL_CALL_DIALING 1u
#define QEAF_CELL_CALL_RINGING 2u
#define QEAF_CELL_CALL_ACTIVE 3u
#define QEAF_CELL_CALL_HOLD 4u
#define QEAF_CELL_CALL_ALERTING 5u
#define QEAF_CELL_CALL_DISCONNECTED 6u

typedef struct {
    char name[32];
    char apn[QEAF_CELL_TEXT];
    uint8_t ipv4;
    uint8_t ipv6;
    uint8_t active;
} qeaf_cell_apn_t;

typedef struct {
    char iccid[QEAF_CELL_ICCID];
    char name[32];
    char smdp[QEAF_CELL_TEXT];
    uint8_t state;
} qeaf_cell_profile_t;

typedef struct {
    qeaf_cell_plmn_t home;
    qeaf_cell_plmn_t serving;
    uint8_t rat;
    uint8_t reg;
    uint8_t sim;
    uint8_t data;
    uint8_t ims;
    uint8_t call;
    uint8_t vowifi;      /* IMS over Wi-Fi instead of LTE */
    uint8_t roaming;
    uint8_t airplane;
    uint8_t bars;
    uint8_t audio_route; /* earpiece / speaker / headset / bluetooth */
    int32_t rsrp_dbm;
    int32_t rsrq_db;
    int32_t sinr_db;
    qeaf_cell_apn_t apns[QEAF_CELL_MAX_APN];
    int32_t apn_count;
    int32_t apn_active;
    qeaf_cell_profile_t profiles[QEAF_CELL_MAX_PROFILES];
    int32_t profile_count;
    int32_t profile_active;
    uint32_t sms_sent;
    uint32_t sms_received;
    uint32_t calls;
    uint32_t dropped;
    uint32_t handovers;
    uint64_t connected_ms;
    uint32_t bytes_up;
    uint32_t bytes_down;
    char number[24];
} qeaf_cell_modem_t;

/* ---- small helpers ----------------------------------------------------- */
static inline void qeaf_cell_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if(dst == NULL || cap == 0) return;
    if(src != NULL) {
        while(src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static inline char *qeaf_cell_put_str(char *p, const char *s)
{
    while(*s != '\0') *p++ = *s++;
    return p;
}

static inline char *qeaf_cell_put_padded(char *p, uint16_t value, int digits)
{
    char digits_buf[6];
    int n = 0;
    if(digits < 1) digits = 1;
    if(digits > 5) digits = 5;
    for(int i = 0; i < digits; i++) {
        digits_buf[i] = (char)('0' + (int)(value % 10u));
        value = (uint16_t)(value / 10u);
    }
    while(n < digits) {
        *p++ = digits_buf[digits - 1 - n];
        n++;
    }
    return p;
}

static inline qeaf_cell_plmn_t qeaf_cell_plmn(uint16_t mcc, uint16_t mnc,
                                              uint8_t mnc_digits)
{
    qeaf_cell_plmn_t out;
    out.mcc = mcc;
    out.mnc = mnc;
    out.mnc_digits = mnc_digits == 3u ? 3u : 2u;
    return out;
}

static inline int qeaf_cell_plmn_equal(qeaf_cell_plmn_t a, qeaf_cell_plmn_t b)
{
    /* 01 and 001 are the same network; compare numeric MNC. */
    return a.mcc == b.mcc && a.mnc == b.mnc;
}

static inline int qeaf_cell_plmn_is_test(qeaf_cell_plmn_t plmn)
{
    return plmn.mcc == QEAF_CELL_TEST_MCC && plmn.mnc == QEAF_CELL_TEST_MNC;
}

/* "001-01" (MNC keeps its declared width). Returns the buffer. */
static inline char *qeaf_cell_plmn_text(qeaf_cell_plmn_t plmn, char *out,
                                       size_t cap)
{
    char buf[10];
    char *p = buf;
    if(out == NULL || cap == 0) return out;
    p = qeaf_cell_put_padded(p, plmn.mcc, 3);
    *p++ = '-';
    p = qeaf_cell_put_padded(p, plmn.mnc, plmn.mnc_digits == 3u ? 3 : 2);
    *p = '\0';
    qeaf_cell_copy(out, cap, buf);
    return out;
}

/* Compact MCC+MNC digits: "00101" or "001001". */
static inline char *qeaf_cell_plmn_digits(qeaf_cell_plmn_t plmn, char *out,
                                         size_t cap)
{
    char buf[10];
    char *p = buf;
    if(out == NULL || cap == 0) return out;
    p = qeaf_cell_put_padded(p, plmn.mcc, 3);
    p = qeaf_cell_put_padded(p, plmn.mnc, plmn.mnc_digits == 3u ? 3 : 2);
    *p = '\0';
    qeaf_cell_copy(out, cap, buf);
    return out;
}

/* Parses "001-01", "001001", "00101" or "001 01". 1 on success. */
static inline int qeaf_cell_plmn_parse(const char *text, qeaf_cell_plmn_t *out)
{
    char digits[8];
    int n = 0;
    if(text == NULL || out == NULL) return 0;
    for(const char *p = text; *p != '\0'; p++) {
        if(*p >= '0' && *p <= '9') {
            if(n >= 6) return 0;
            digits[n++] = *p;
        } else if(*p != '-' && *p != ' ') {
            return 0;
        }
    }
    if(n != 5 && n != 6) return 0;
    uint16_t mcc = (uint16_t)((digits[0] - '0') * 100 + (digits[1] - '0') * 10 +
                              (digits[2] - '0'));
    uint16_t mnc = (uint16_t)(digits[3] - '0');
    for(int i = 4; i < n; i++) mnc = (uint16_t)(mnc * 10u + (uint16_t)(digits[i] - '0'));
    *out = qeaf_cell_plmn(mcc, mnc, n == 6 ? 3u : 2u);
    return 1;
}

/* The ePDG FQDN a Wi-Fi Calling phone resolves, per 3GPP TS 23.003:
 * epdg.epc.mnc<MNC>.mcc<MCC>.pub.3gppnetwork.org (MNC always 3 digits). */
static inline char *qeaf_cell_epdg_fqdn(qeaf_cell_plmn_t plmn, char *out,
                                       size_t cap)
{
    char buf[QEAF_CELL_FQDN];
    char *p = buf;
    if(out == NULL || cap == 0) return out;
    p = qeaf_cell_put_str(p, "epdg.epc.mnc");
    p = qeaf_cell_put_padded(p, plmn.mnc, 3);
    p = qeaf_cell_put_str(p, ".mcc");
    p = qeaf_cell_put_padded(p, plmn.mcc, 3);
    p = qeaf_cell_put_str(p, ".pub.3gppnetwork.org");
    *p = '\0';
    qeaf_cell_copy(out, cap, buf);
    return out;
}

/* ---- names for a settings / status UI ---------------------------------- */
static inline const char *qeaf_cell_rat_name(uint8_t rat)
{
    switch(rat) {
    case QEAF_CELL_RAT_GSM: return "GSM";
    case QEAF_CELL_RAT_UMTS: return "UMTS";
    case QEAF_CELL_RAT_LTE: return "LTE";
    case QEAF_CELL_RAT_NR: return "NR";
    default: return "none";
    }
}

static inline int qeaf_cell_rat_generation(uint8_t rat)
{
    switch(rat) {
    case QEAF_CELL_RAT_GSM: return 2;
    case QEAF_CELL_RAT_UMTS: return 3;
    case QEAF_CELL_RAT_LTE: return 4;
    case QEAF_CELL_RAT_NR: return 5;
    default: return 0;
    }
}

static inline const char *qeaf_cell_reg_name(uint8_t reg)
{
    switch(reg) {
    case QEAF_CELL_REG_SEARCHING: return "searching";
    case QEAF_CELL_REG_HOME: return "home";
    case QEAF_CELL_REG_ROAMING: return "roaming";
    case QEAF_CELL_REG_DENIED: return "denied";
    case QEAF_CELL_REG_EMERGENCY: return "emergency";
    default: return "deregistered";
    }
}

static inline const char *qeaf_cell_sim_name(uint8_t sim)
{
    switch(sim) {
    case QEAF_CELL_SIM_PIN_REQUIRED: return "pin-required";
    case QEAF_CELL_SIM_PUK_REQUIRED: return "puk-required";
    case QEAF_CELL_SIM_READY: return "ready";
    case QEAF_CELL_SIM_BLOCKED: return "blocked";
    default: return "absent";
    }
}

static inline const char *qeaf_cell_data_name(uint8_t data)
{
    switch(data) {
    case QEAF_CELL_DATA_CONNECTING: return "connecting";
    case QEAF_CELL_DATA_CONNECTED: return "connected";
    case QEAF_CELL_DATA_SUSPENDED: return "suspended";
    default: return "disconnected";
    }
}

static inline const char *qeaf_cell_ims_name(uint8_t ims)
{
    switch(ims) {
    case QEAF_CELL_IMS_REGISTERING: return "registering";
    case QEAF_CELL_IMS_REGISTERED: return "registered";
    default: return "down";
    }
}

static inline const char *qeaf_cell_call_name(uint8_t call)
{
    switch(call) {
    case QEAF_CELL_CALL_DIALING: return "dialing";
    case QEAF_CELL_CALL_RINGING: return "ringing";
    case QEAF_CELL_CALL_ACTIVE: return "active";
    case QEAF_CELL_CALL_HOLD: return "hold";
    case QEAF_CELL_CALL_ALERTING: return "alerting";
    case QEAF_CELL_CALL_DISCONNECTED: return "disconnected";
    default: return "idle";
    }
}

/* RSRP -> bars, the thresholds a phone status bar uses. */
static inline int32_t qeaf_cell_signal_bars(int32_t rsrp_dbm)
{
    if(rsrp_dbm >= -80) return 5;
    if(rsrp_dbm >= -90) return 4;
    if(rsrp_dbm >= -100) return 3;
    if(rsrp_dbm >= -110) return 2;
    if(rsrp_dbm >= -120) return 1;
    return 0;
}

static inline const char *qeaf_cell_signal_label(int32_t bars)
{
    if(bars >= 4) return "good";
    if(bars >= 2) return "fair";
    if(bars >= 1) return "weak";
    return "none";
}

/* ---- modem lifecycle --------------------------------------------------- */
static inline void qeaf_cell_init(qeaf_cell_modem_t *modem, uint16_t home_mcc,
                                  uint16_t home_mnc, uint8_t mnc_digits)
{
    if(modem == NULL) return;
    for(size_t i = 0; i < sizeof(*modem); i++) ((uint8_t *)modem)[i] = 0;
    modem->home = qeaf_cell_plmn(home_mcc, home_mnc, mnc_digits);
    modem->serving = qeaf_cell_plmn(0, 0, 2);
    modem->sim = QEAF_CELL_SIM_ABSENT;
    modem->reg = QEAF_CELL_REG_DEREGISTERED;
    modem->data = QEAF_CELL_DATA_DISCONNECTED;
    modem->ims = QEAF_CELL_IMS_DOWN;
    modem->call = QEAF_CELL_CALL_IDLE;
    modem->rsrp_dbm = -140;
    modem->apn_active = -1;
    modem->profile_active = -1;
    modem->audio_route = 0;   /* earpiece */
}

static inline void qeaf_cell_radio_off(qeaf_cell_modem_t *modem)
{
    if(modem == NULL) return;
    modem->serving = qeaf_cell_plmn(0, 0, 2);
    modem->reg = QEAF_CELL_REG_DEREGISTERED;
    modem->rat = QEAF_CELL_RAT_NONE;
    modem->bars = 0;
    modem->data = QEAF_CELL_DATA_DISCONNECTED;
    modem->ims = QEAF_CELL_IMS_DOWN;
    modem->vowifi = 0;
    modem->call = QEAF_CELL_CALL_IDLE;
    modem->apn_active = -1;
    for(int32_t i = 0; i < modem->apn_count; i++) modem->apns[i].active = 0;
}

static inline void qeaf_cell_airplane(qeaf_cell_modem_t *modem, int enabled)
{
    if(modem == NULL) return;
    modem->airplane = enabled ? 1u : 0u;
    if(enabled) qeaf_cell_radio_off(modem);
}

static inline int qeaf_cell_insert_sim(qeaf_cell_modem_t *modem, int pin_required)
{
    if(modem == NULL) return -1;
    modem->sim = pin_required ? QEAF_CELL_SIM_PIN_REQUIRED : QEAF_CELL_SIM_READY;
    return 0;
}

/* A wrong PIN in this model lands on PUK: the real card counts retries, but
 * the app-side contract is the same (stop and ask the carrier). */
static inline int qeaf_cell_unlock_sim(qeaf_cell_modem_t *modem, int pin_correct)
{
    if(modem == NULL || modem->sim != QEAF_CELL_SIM_PIN_REQUIRED) return -1;
    if(!pin_correct) {
        modem->sim = QEAF_CELL_SIM_PUK_REQUIRED;
        return -1;
    }
    modem->sim = QEAF_CELL_SIM_READY;
    return 0;
}

static inline void qeaf_cell_remove_sim(qeaf_cell_modem_t *modem)
{
    if(modem == NULL) return;
    modem->sim = QEAF_CELL_SIM_ABSENT;
    qeaf_cell_radio_off(modem);
}

/* ---- network selection ------------------------------------------------- */
static inline int qeaf_cell_scan(qeaf_cell_modem_t *modem)
{
    if(modem == NULL || modem->sim != QEAF_CELL_SIM_READY || modem->airplane)
        return -1;
    modem->reg = QEAF_CELL_REG_SEARCHING;
    modem->serving = qeaf_cell_plmn(0, 0, 2);
    return 0;
}

static inline int qeaf_cell_register(qeaf_cell_modem_t *modem,
                                     qeaf_cell_plmn_t plmn, uint8_t rat)
{
    if(modem == NULL || modem->sim != QEAF_CELL_SIM_READY || modem->airplane)
        return -1;
    modem->serving = plmn;
    modem->rat = rat;
    modem->roaming = qeaf_cell_plmn_equal(plmn, modem->home) ? 0u : 1u;
    modem->reg = modem->roaming ? QEAF_CELL_REG_ROAMING : QEAF_CELL_REG_HOME;
    return (int)modem->reg;
}

static inline void qeaf_cell_register_denied(qeaf_cell_modem_t *modem)
{
    if(modem == NULL) return;
    modem->reg = QEAF_CELL_REG_DENIED;
    modem->data = QEAF_CELL_DATA_DISCONNECTED;
    modem->ims = QEAF_CELL_IMS_DOWN;
    modem->vowifi = 0;
    if(modem->call != QEAF_CELL_CALL_IDLE) {
        modem->dropped++;
        modem->call = QEAF_CELL_CALL_IDLE;
    }
}

static inline void qeaf_cell_signal(qeaf_cell_modem_t *modem, int32_t rsrp_dbm,
                                    int32_t rsrq_db, int32_t sinr_db)
{
    if(modem == NULL) return;
    modem->rsrp_dbm = rsrp_dbm;
    modem->rsrq_db = rsrq_db;
    modem->sinr_db = sinr_db;
    modem->bars = (uint8_t)qeaf_cell_signal_bars(rsrp_dbm);
}

/* ---- packet data ------------------------------------------------------- */
static inline int32_t qeaf_cell_add_apn(qeaf_cell_modem_t *modem,
                                        const char *name, const char *apn,
                                        int ipv4, int ipv6)
{
    if(modem == NULL || apn == NULL) return -1;
    if(modem->apn_count >= QEAF_CELL_MAX_APN) return -1;
    int32_t index = modem->apn_count++;
    qeaf_cell_apn_t *slot = &modem->apns[index];
    qeaf_cell_copy(slot->name, sizeof(slot->name), name);
    qeaf_cell_copy(slot->apn, sizeof(slot->apn), apn);
    slot->ipv4 = ipv4 ? 1u : 0u;
    slot->ipv6 = ipv6 ? 1u : 0u;
    slot->active = 0;
    return index;
}

static inline int qeaf_cell_attach_data(qeaf_cell_modem_t *modem, int32_t index)
{
    if(modem == NULL || index < 0 || index >= modem->apn_count) return -1;
    if(modem->reg != QEAF_CELL_REG_HOME && modem->reg != QEAF_CELL_REG_ROAMING)
        return -1;
    if(modem->apn_active >= 0) modem->apns[modem->apn_active].active = 0;
    modem->apn_active = index;
    modem->apns[index].active = 1;
    modem->data = QEAF_CELL_DATA_CONNECTING;
    return 0;
}

static inline int qeaf_cell_data_connected(qeaf_cell_modem_t *modem)
{
    if(modem == NULL || modem->data != QEAF_CELL_DATA_CONNECTING) return -1;
    modem->data = QEAF_CELL_DATA_CONNECTED;
    return 0;
}

static inline void qeaf_cell_detach_data(qeaf_cell_modem_t *modem)
{
    if(modem == NULL) return;
    if(modem->apn_active >= 0) modem->apns[modem->apn_active].active = 0;
    modem->apn_active = -1;
    modem->data = QEAF_CELL_DATA_DISCONNECTED;
    modem->ims = QEAF_CELL_IMS_DOWN;
    modem->vowifi = 0;
}

/* ---- IMS, Wi-Fi Calling, calls and SMS ---------------------------------- */
static inline int qeaf_cell_ims_register(qeaf_cell_modem_t *modem, int vowifi)
{
    if(modem == NULL || modem->data != QEAF_CELL_DATA_CONNECTED) return -1;
    modem->ims = QEAF_CELL_IMS_REGISTERING;
    modem->vowifi = vowifi ? 1u : 0u;
    return 0;
}

static inline int qeaf_cell_ims_registered(qeaf_cell_modem_t *modem)
{
    if(modem == NULL || modem->ims != QEAF_CELL_IMS_REGISTERING) return -1;
    modem->ims = QEAF_CELL_IMS_REGISTERED;
    return 0;
}

static inline void qeaf_cell_ims_deregister(qeaf_cell_modem_t *modem)
{
    if(modem == NULL) return;
    modem->ims = QEAF_CELL_IMS_DOWN;
    modem->vowifi = 0;
    modem->call = QEAF_CELL_CALL_IDLE;
}

/* Moves an active IMS session between LTE and Wi-Fi Calling. */
static inline int qeaf_cell_handover(qeaf_cell_modem_t *modem, int to_vowifi)
{
    if(modem == NULL || modem->ims != QEAF_CELL_IMS_REGISTERED) return -1;
    modem->vowifi = to_vowifi ? 1u : 0u;
    modem->handovers++;
    return 0;
}

static inline int qeaf_cell_dial(qeaf_cell_modem_t *modem, const char *number)
{
    if(modem == NULL || modem->ims != QEAF_CELL_IMS_REGISTERED) return -1;
    if(modem->call != QEAF_CELL_CALL_IDLE) return -1;
    modem->call = QEAF_CELL_CALL_DIALING;
    modem->calls++;
    qeaf_cell_copy(modem->number, sizeof(modem->number), number);
    return 0;
}

static inline int qeaf_cell_incoming(qeaf_cell_modem_t *modem, const char *number)
{
    if(modem == NULL || modem->call != QEAF_CELL_CALL_IDLE) return -1;
    modem->call = QEAF_CELL_CALL_RINGING;
    qeaf_cell_copy(modem->number, sizeof(modem->number), number);
    return 0;
}

static inline int qeaf_cell_answer(qeaf_cell_modem_t *modem)
{
    if(modem == NULL || modem->call != QEAF_CELL_CALL_RINGING) return -1;
    modem->call = QEAF_CELL_CALL_ACTIVE;
    return 0;
}

static inline int qeaf_cell_hold(qeaf_cell_modem_t *modem)
{
    if(modem == NULL) return -1;
    if(modem->call == QEAF_CELL_CALL_ACTIVE) modem->call = QEAF_CELL_CALL_HOLD;
    else if(modem->call == QEAF_CELL_CALL_HOLD) modem->call = QEAF_CELL_CALL_ACTIVE;
    else return -1;
    return 0;
}

static inline void qeaf_cell_hangup(qeaf_cell_modem_t *modem)
{
    if(modem == NULL) return;
    modem->call = QEAF_CELL_CALL_IDLE;
    modem->number[0] = '\0';
}

/* Emergency calls do not need a SIM or a registered network. */
static inline int qeaf_cell_emergency(qeaf_cell_modem_t *modem, const char *number)
{
    if(modem == NULL || modem->call != QEAF_CELL_CALL_IDLE) return -1;
    modem->reg = QEAF_CELL_REG_EMERGENCY;
    modem->call = QEAF_CELL_CALL_DIALING;
    modem->calls++;
    qeaf_cell_copy(modem->number, sizeof(modem->number), number);
    return 0;
}

static inline int qeaf_cell_send_sms(qeaf_cell_modem_t *modem, uint32_t bytes)
{
    if(modem == NULL || modem->ims != QEAF_CELL_IMS_REGISTERED ||
       modem->data != QEAF_CELL_DATA_CONNECTED) return -1;
    modem->sms_sent++;
    modem->bytes_up += bytes;
    return 0;
}

static inline int qeaf_cell_receive_sms(qeaf_cell_modem_t *modem, uint32_t bytes)
{
    if(modem == NULL || modem->sim != QEAF_CELL_SIM_READY) return -1;
    modem->sms_received++;
    modem->bytes_down += bytes;
    return 0;
}

/* Counts connected time while packet data is up. */
static inline void qeaf_cell_tick(qeaf_cell_modem_t *modem, uint32_t dt_ms)
{
    if(modem == NULL) return;
    if(modem->data == QEAF_CELL_DATA_CONNECTED && !modem->airplane)
        modem->connected_ms += dt_ms;
}

/* ---- eSIM profiles ----------------------------------------------------- */
static inline int32_t qeaf_cell_add_profile(qeaf_cell_modem_t *modem,
                                            const char *iccid, const char *name,
                                            const char *smdp)
{
    if(modem == NULL || iccid == NULL) return -1;
    if(modem->profile_count >= QEAF_CELL_MAX_PROFILES) return -1;
    int32_t index = modem->profile_count++;
    qeaf_cell_profile_t *profile = &modem->profiles[index];
    qeaf_cell_copy(profile->iccid, sizeof(profile->iccid), iccid);
    qeaf_cell_copy(profile->name, sizeof(profile->name), name);
    qeaf_cell_copy(profile->smdp, sizeof(profile->smdp), smdp);
    profile->state = QEAF_CELL_PROFILE_DISABLED;
    return index;
}

/* Exactly one profile is enabled; enabling one makes the eSIM usable. */
static inline int qeaf_cell_enable_profile(qeaf_cell_modem_t *modem, int32_t index)
{
    if(modem == NULL || index < 0 || index >= modem->profile_count) return -1;
    for(int32_t i = 0; i < modem->profile_count; i++)
        modem->profiles[i].state = QEAF_CELL_PROFILE_DISABLED;
    modem->profiles[index].state = QEAF_CELL_PROFILE_ENABLED;
    modem->profile_active = index;
    modem->sim = QEAF_CELL_SIM_READY;
    return 0;
}

/* Parses the activation code a carrier hands out: LPA:1$<smdp>$<matching-id>. */
static inline int qeaf_cell_parse_activation_code(const char *code, char *smdp,
                                                  size_t smdp_cap,
                                                  char *matching,
                                                  size_t matching_cap)
{
    if(code == NULL) return 0;
    const char *p = code;
    if(!(p[0] == 'L' && p[1] == 'P' && p[2] == 'A' && p[3] == ':')) return 0;
    p += 4;
    while(*p != '\0' && *p != '$') p++;   /* version, normally "1" */
    if(*p != '$') return 0;
    p++;
    const char *start = p;
    while(*p != '\0' && *p != '$') p++;
    if(p == start) return 0;
    if(smdp != NULL && smdp_cap > 0) {
        size_t n = (size_t)(p - start);
        if(n >= smdp_cap) n = smdp_cap - 1;
        for(size_t i = 0; i < n; i++) smdp[i] = start[i];
        smdp[n] = '\0';
    }
    if(matching != NULL && matching_cap > 0) {
        if(*p == '$') p++;
        qeaf_cell_copy(matching, matching_cap, p);
    }
    return 1;
}

/* ---- OS driver alignment ------------------------------------------------
 * The Redmi Note 7 Pro (Qualcomm SM6150) driver stack is bare-metal Rust
 * under D:\os-system\REDMI-NOTE-7-PRO\drives:
 *   - drv-telephony: MSS modem bring-up over GLINK/QRTR + QMI, UIM (SIM),
 *     VOICE, WDS (data), WMS (SMS), DMS, the SMS PDU codec and Call state;
 *   - drv-audio: SoundWire, WCD9375 mixer paths + MBHC jack detection,
 *     TAS2563 speaker amp and LPASS AFE ports.
 * A QEN app never touches those registers. These ids let the app-side model
 * use the same vocabulary as the OS services built from the drivers.
 * ---------------------------------------------------------------------- */
#define QEAF_CELL_QMI_UIM 0x0Bu
#define QEAF_CELL_QMI_VOICE 0x09u
#define QEAF_CELL_QMI_WDS 0x01u
#define QEAF_CELL_QMI_WMS 0x05u
#define QEAF_CELL_QMI_DMS 0x02u

#define QEAF_CELL_MODEM_POWER_RAILS 0u
#define QEAF_CELL_MODEM_LOAD_FIRMWARE 1u
#define QEAF_CELL_MODEM_AUTH_RESET 2u
#define QEAF_CELL_MODEM_WAIT_READY 3u
#define QEAF_CELL_MODEM_GLINK_EDGE 4u
#define QEAF_CELL_MODEM_QMI_SERVICES 5u
#define QEAF_CELL_MODEM_ONLINE 6u
#define QEAF_CELL_MODEM_NONE 0xFFu

static inline const char *qeaf_cell_modem_step_name(uint8_t step)
{
    switch(step) {
    case QEAF_CELL_MODEM_POWER_RAILS: return "power-rails";
    case QEAF_CELL_MODEM_LOAD_FIRMWARE: return "load-firmware";
    case QEAF_CELL_MODEM_AUTH_RESET: return "auth-reset";
    case QEAF_CELL_MODEM_WAIT_READY: return "wait-ready";
    case QEAF_CELL_MODEM_GLINK_EDGE: return "glink-edge";
    case QEAF_CELL_MODEM_QMI_SERVICES: return "qmi-services";
    case QEAF_CELL_MODEM_ONLINE: return "online";
    default: return "none";
    }
}

static inline uint8_t qeaf_cell_modem_next(uint8_t step)
{
    return step >= QEAF_CELL_MODEM_ONLINE ? QEAF_CELL_MODEM_NONE
                                          : (uint8_t)(step + 1u);
}

/* Call events and state machine, identical to drv-telephony::Call. */
#define QEAF_CELL_EVENT_DIAL 0u
#define QEAF_CELL_EVENT_INCOMING 1u
#define QEAF_CELL_EVENT_REMOTE_ALERTING 2u
#define QEAF_CELL_EVENT_REMOTE_ANSWERED 3u
#define QEAF_CELL_EVENT_ACCEPT 4u
#define QEAF_CELL_EVENT_REJECT 5u
#define QEAF_CELL_EVENT_HANGUP 6u
#define QEAF_CELL_EVENT_HOLD 7u
#define QEAF_CELL_EVENT_RESUME 8u
#define QEAF_CELL_EVENT_REMOTE_HANGUP 9u

typedef struct {
    uint8_t state;
    uint8_t muted;
    int32_t id;      /* -1 when no call */
} qeaf_cell_call_t;

static inline qeaf_cell_call_t qeaf_cell_call_init(void)
{
    qeaf_cell_call_t call;
    call.state = QEAF_CELL_CALL_IDLE;
    call.muted = 0;
    call.id = -1;
    return call;
}

static inline const char *qeaf_cell_call_event_name(uint8_t event)
{
    switch(event) {
    case QEAF_CELL_EVENT_DIAL: return "dial";
    case QEAF_CELL_EVENT_INCOMING: return "incoming";
    case QEAF_CELL_EVENT_REMOTE_ALERTING: return "remote-alerting";
    case QEAF_CELL_EVENT_REMOTE_ANSWERED: return "remote-answered";
    case QEAF_CELL_EVENT_ACCEPT: return "accept";
    case QEAF_CELL_EVENT_REJECT: return "reject";
    case QEAF_CELL_EVENT_HANGUP: return "hangup";
    case QEAF_CELL_EVENT_HOLD: return "hold";
    case QEAF_CELL_EVENT_RESUME: return "resume";
    case QEAF_CELL_EVENT_REMOTE_HANGUP: return "remote-hangup";
    default: return "unknown";
    }
}

/* Returns the new state, or -1 on an invalid transition (protocol error). */
static inline int qeaf_cell_call_handle(qeaf_cell_call_t *call, uint8_t event,
                                       uint8_t call_id)
{
    if(call == NULL) return -1;
    if(call->state == QEAF_CELL_CALL_DISCONNECTED) return (int)call->state;
    uint8_t state = call->state;
    uint8_t next = state;
    switch(event) {
    case QEAF_CELL_EVENT_DIAL:
        if(state != QEAF_CELL_CALL_IDLE) return -1;
        call->id = (int32_t)call_id;
        next = QEAF_CELL_CALL_DIALING;
        break;
    case QEAF_CELL_EVENT_INCOMING:
        if(state != QEAF_CELL_CALL_IDLE) return -1;
        call->id = (int32_t)call_id;
        next = QEAF_CELL_CALL_ALERTING;
        break;
    case QEAF_CELL_EVENT_REMOTE_ALERTING:
        if(state != QEAF_CELL_CALL_DIALING) return -1;
        next = QEAF_CELL_CALL_ALERTING;
        break;
    case QEAF_CELL_EVENT_REMOTE_ANSWERED:
    case QEAF_CELL_EVENT_ACCEPT:
        if(state != QEAF_CELL_CALL_DIALING && state != QEAF_CELL_CALL_ALERTING)
            return -1;
        next = QEAF_CELL_CALL_ACTIVE;
        break;
    case QEAF_CELL_EVENT_REJECT:
        if(state != QEAF_CELL_CALL_ALERTING) return -1;
        next = QEAF_CELL_CALL_DISCONNECTED;
        break;
    case QEAF_CELL_EVENT_HOLD:
        if(state != QEAF_CELL_CALL_ACTIVE) return -1;
        next = QEAF_CELL_CALL_HOLD;
        break;
    case QEAF_CELL_EVENT_RESUME:
        if(state != QEAF_CELL_CALL_HOLD) return -1;
        next = QEAF_CELL_CALL_ACTIVE;
        break;
    case QEAF_CELL_EVENT_HANGUP:
    case QEAF_CELL_EVENT_REMOTE_HANGUP:
        if(state == QEAF_CELL_CALL_DISCONNECTED) {
            next = QEAF_CELL_CALL_DISCONNECTED;
        } else if(state == QEAF_CELL_CALL_DIALING ||
                  state == QEAF_CELL_CALL_ALERTING ||
                  state == QEAF_CELL_CALL_ACTIVE ||
                  state == QEAF_CELL_CALL_HOLD) {
            next = QEAF_CELL_CALL_DISCONNECTED;
        } else {
            return -1;
        }
        break;
    default:
        return -1;
    }
    call->state = next;
    return (int)next;
}

static inline int qeaf_cell_call_mute(qeaf_cell_call_t *call, int muted)
{
    if(call == NULL || call->state != QEAF_CELL_CALL_ACTIVE) return -1;
    call->muted = muted ? 1u : 0u;
    return 0;
}

static inline void qeaf_cell_call_reset(qeaf_cell_call_t *call)
{
    if(call == NULL) return;
    call->state = QEAF_CELL_CALL_IDLE;
    call->muted = 0;
    call->id = -1;
}

/* Audio jack, from drv-audio's WCD9375 MBHC policy. */
#define QEAF_CELL_JACK_NONE 0u
#define QEAF_CELL_JACK_HEADPHONE 1u
#define QEAF_CELL_JACK_HEADSET 2u
#define QEAF_CELL_JACK_LINE_OUT 3u
#define QEAF_CELL_MBHC_DEBOUNCE_MS 500u

static inline uint8_t qeaf_cell_jack_classify(uint32_t ohm)
{
    if(ohm <= 30u) return QEAF_CELL_JACK_LINE_OUT;
    if(ohm < 1500u) return QEAF_CELL_JACK_HEADSET;
    return QEAF_CELL_JACK_HEADPHONE;
}

/* Mic-button index for a measured impedance, or -1. */
static inline int32_t qeaf_cell_jack_button(uint32_t ohm)
{
    static const uint32_t low[4] = { 0u, 100u, 300u, 550u };
    static const uint32_t high[4] = { 70u, 200u, 450u, 750u };
    for(int32_t i = 0; i < 4; i++)
        if(ohm >= low[i] && ohm <= high[i]) return i;
    return -1;
}

static inline const char *qeaf_cell_jack_name(uint8_t jack)
{
    switch(jack) {
    case QEAF_CELL_JACK_HEADPHONE: return "headphone";
    case QEAF_CELL_JACK_HEADSET: return "headset";
    case QEAF_CELL_JACK_LINE_OUT: return "line-out";
    default: return "none";
    }
}

/* Call audio routes the codec/amp drivers can select. */
#define QEAF_CELL_ROUTE_EARPIECE 0u
#define QEAF_CELL_ROUTE_SPEAKER 1u
#define QEAF_CELL_ROUTE_HEADSET 2u
#define QEAF_CELL_ROUTE_BLUETOOTH 3u

static inline const char *qeaf_cell_route_name(uint8_t route)
{
    switch(route) {
    case QEAF_CELL_ROUTE_SPEAKER: return "speaker";
    case QEAF_CELL_ROUTE_HEADSET: return "headset";
    case QEAF_CELL_ROUTE_BLUETOOTH: return "bluetooth";
    default: return "earpiece";
    }
}

static inline void qeaf_cell_set_audio_route(qeaf_cell_modem_t *modem,
                                            uint8_t route)
{
    if(modem == NULL || route > QEAF_CELL_ROUTE_BLUETOOTH) return;
    modem->audio_route = route;
}

/* Applies the MBHC result: a wired headset routes call audio to the jack. */
static inline uint8_t qeaf_cell_apply_jack(qeaf_cell_modem_t *modem, uint32_t ohm)
{
    if(modem == NULL) return QEAF_CELL_JACK_NONE;
    uint8_t jack = qeaf_cell_jack_classify(ohm);
    if(jack == QEAF_CELL_JACK_HEADSET || jack == QEAF_CELL_JACK_HEADPHONE)
        modem->audio_route = QEAF_CELL_ROUTE_HEADSET;
    else
        modem->audio_route = QEAF_CELL_ROUTE_EARPIECE;
    return jack;
}

/* SMS encodings the modem's WMS path decodes. */
#define QEAF_CELL_SMS_GSM7 0u
#define QEAF_CELL_SMS_UCS2 1u

static inline const char *qeaf_cell_sms_encoding_name(uint8_t encoding)
{
    return encoding == QEAF_CELL_SMS_UCS2 ? "ucs2" : "gsm7";
}

#endif /* VQEAF_QEAF_CELLULAR_H */
