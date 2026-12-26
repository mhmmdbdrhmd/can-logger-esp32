/* ============================================================================
 *  dash.h - the operator's own dashboard, and the values they can send back
 *
 *  Everything the logger displays already comes from the DBC on the card. This
 *  is the layer that lets someone say HOW they want it displayed: a grid of
 *  cells, each one naming a signal and a way of drawing it, plus a list of
 *  values they can write back to the bus.
 *
 *  WHY THIS IS DATA AND NOT CODE
 *  -----------------------------
 *  The same reason the frame map is. A speedometer for a 0-50 km/h machine, a
 *  centre-zero dial for a +/-45 degree steering angle and a tank gauge for
 *  hydraulic oil are three arrangements of the same firmware, not three builds
 *  of it. Nothing here names a signal, a unit or a range; the config does.
 *
 *  WHERE IT LIVES
 *  --------------
 *  Two places, with one rule. NVS - the ESP32's own flash - is the live copy,
 *  so a layout survives a card swap or a reformat. /dash.cfg on the card is the
 *  same thing as text, so it can be edited in any editor, copied between
 *  loggers, and kept in version control.
 *
 *  At boot the card wins IF the file changed: dashStore remembers a hash of the
 *  text it last agreed with, and re-imports only when what is on the card no
 *  longer matches it. Saving from the browser writes both. The effect is the
 *  one people expect - whichever you edited last is the one you get - without
 *  either copy silently overwriting the other on every boot.
 *
 *  THE FORMAT
 *  ----------
 *      grid <cols> <rows>
 *      poll <ms>
 *      cell <slot> widget=gauge sig=Drive.Speed lo=0 hi=50 label="Ground speed"
 *      send <index> label="Tyre size" sig=WheelInfo.TireSize lo=400 hi=1200
 *      send <index> label="Cmd amp"   sig=ABS_Cmd.Cmd_Amp msel=Cmd_Op mxc=16
 *      send <index> label="Reset trip" id=0x600 data=2F10200001000000
 *
 *  Key=value, order-independent, values quoted when they contain spaces, and
 *  unknown keys are skipped rather than rejected - the same tolerance the DBC
 *  parser has, and for the same reason: a config written by a later version
 *  should degrade, not fail.
 * ==========================================================================*/
#pragma once

#include <Arduino.h>
#include "config.h"
#include "dbc.h"

#define DASH_REF_MAX    (DBC_NAME_MAX * 2)   /* "Message.Signal" plus the nul */
#define DASH_LABEL_MAX  24
#define DASH_UNIT_MAX   DBC_UNIT_MAX
#define DASH_LINE_MAX   200

/* How a cell draws its signal.
 *
 * The set is chosen to cover the shapes a machine bus actually produces rather
 * than to be exhaustive: something that sweeps up from zero, something that
 * sweeps either side of zero, something that fills, something that is just a
 * number, and something that is a named state. Everything on a vehicle,
 * hydraulic rig or test bench is one of those five wearing different clothes. */
enum DashWidget : uint8_t {
  DW_GAUGE = 0,   /* 240-degree dial with a needle: speed, rpm, flow          */
  DW_ARC,         /* compact half dial: pressure, load, duty                  */
  DW_ANGLE,       /* centre-zero, sweeps both ways: steering, tilt, roll      */
  DW_COMPASS,     /* full circle: heading, yaw, crank position                */
  DW_BAR,         /* horizontal bar: percentages and generic ranges           */
  DW_LEVEL,       /* vertical tank: fuel, oil, hydraulic level                */
  DW_THERMO,      /* thermometer: coolant, oil and ambient temperature        */
  DW_NUMBER,      /* large numeric readout: counters, anything unbounded      */
  DW_SPARK,       /* number plus a rolling trace: trends and drift            */
  DW_STATE,       /* coloured pill showing a VAL_ label: gear, mode, faults   */
  DW_COUNT
};

/* Cell flags. warn/crit are optional, so their presence is a flag rather than
 * a sentinel value - a NaN that has to survive a text round trip is a bug
 * waiting to happen. */
#define DF_HAS_WARN  0x01
#define DF_HAS_CRIT  0x02
#define DF_LOW_BAD   0x04   /* the LOW end is the dangerous one (oil level)  */

struct DashCell {
  uint8_t widget;
  uint8_t flags;
  uint8_t dec;                     /* decimal places, 255 = follow the signal */

  /* Which bus's frame map `ref` is resolved against: 0 = CAN1, 1 = CAN2.
   * Defaults to 0 when a saved layout does not say, so every dash.cfg written
   * by the single-bus logger keeps working and keeps meaning what it meant. */
  uint8_t bus;

  /* The signal is stored by name, not by index. An index is smaller and would
   * quietly point at a different signal the first time a message is added to
   * the DBC; the name is the identity and the index is resolved at load. */
  char    ref[DASH_REF_MAX];
  int16_t sig;                     /* resolved index, -1 = not in this DBC   */

  char    label[DASH_LABEL_MAX];   /* empty = use the signal's own name      */
  char    unit[DASH_UNIT_MAX];     /* empty = use the DBC unit               */

  float   lo, hi;
  float   warn, crit;
};

static inline bool dashCellUsed(const DashCell &c) { return c.ref[0] != '\0'; }

/* ---------------------------------------------------------------------------
 *  Values that can be written back to the bus.
 * -------------------------------------------------------------------------*/
#define TXK_SIGNAL 0    /* encode one DBC signal into its message            */
#define TXK_RAW    1    /* a fixed frame, byte for byte                      */

/* How the value is asked for on the machine. This is the whole point of
 * setting these up beforehand: a tyre size is not a number somebody should be
 * typing while standing next to a running machine, it is one of four sizes the
 * fleet actually uses. Getting the input right is what turns a text box into a
 * decision that cannot be fat-fingered. */
#define TXI_NUMBER 0    /* type it. The fallback, not the default.           */
#define TXI_SLIDER 1    /* drag between the limits, with the number shown    */
#define TXI_TOGGLE 2    /* two states, each with its own label               */
#define TXI_ENUM   3    /* the DBC's own VAL_ labels, as a list              */
#define TXI_CHOICE 4    /* a list written by whoever set this up             */

struct TxCommand {
  uint8_t  kind;
  uint8_t  style;                 /* TXI_*                                  */

  /* Which bus this command is sent on, and whose frame map `ref` resolves
   * against. Defaults to 0 = CAN1 for a layout that does not say. A setpoint
   * is a thing you do to a machine, so sending it down the wrong bus is not a
   * cosmetic error - it is the reason this is stored explicitly rather than
   * inferred from wherever the identifier happens to appear. */
  uint8_t  bus;

  char     label[DASH_LABEL_MAX];

  /* The list behind TXI_CHOICE and TXI_TOGGLE, as "value:label|value:label".
   * Kept as the text it was written in rather than parsed into a table: the
   * firmware never needs to understand it - it only has to store it, serve it
   * and write it back unchanged - and a list of four tyre sizes does not
   * justify a parser and an array on a microcontroller. */
  char     choices[TX_CHOICES_MAX];

  /* TXK_SIGNAL */
  char     ref[DASH_REF_MAX];
  int16_t  sig;
  int16_t  msg;
  char     unit[DASH_UNIT_MAX];
  float    lo, hi, step, preset;
  uint8_t  dec;

  /* THE MANUAL MULTIPLEX OVERRIDE, for a .dbc that multiplexes in fact and does
   * not say so: payload signals sharing bits, an opcode byte in front of them,
   * and no M or m<code> marker anywhere in the file.
   *
   * `muxSel` names the signal OF THIS MESSAGE that selects the payload, and
   * `muxCode` is the code THIS value travels under. Both or neither: knowing
   * that Cmd_Op selects does not say that Cmd_Amp means opcode 16, so a
   * selector without a code cannot build a frame and is refused.
   *
   * A frame map that declares the multiplexing wins - the file is the better
   * place to say it, and these two exist for the file you have rather than the
   * file you want. Nothing is ever inferred from the bit layout: overlapping
   * signals are a hint a person can read, and guessing writes a real command to
   * a real ECU.
   *
   * Carried on the value rather than looked up, because the page needs it with
   * no frame map loaded at all - opening the browser before a .dbc reaches the
   * card, or after the map has been swapped for another one.
   *
   * `mux=1` was written by an earlier version to mark a value as one payload of
   * a multiplexed message. The message name and the frame map say that now, so
   * it is read from an old file and not written back. */
  char     muxSel[DBC_NAME_MAX];
  int16_t  muxCode;                /* -1 when muxSel is empty                */

  /* TXK_RAW */
  uint32_t id;
  uint8_t  ext;
  uint8_t  len;
  uint8_t  data[8];

  /* 0 = send once. Otherwise the frame is repeated at this period for as long
   * as it stays enabled, which is what parameter servers on a machine bus
   * generally want - a value written once and never refreshed is treated as
   * stale by plenty of ECUs. */
  uint16_t cyclicMs;
};

static inline bool txCommandUsed(const TxCommand &c) { return c.label[0] != '\0'; }

/* ---------------------------------------------------------------------------
 *  The whole saved configuration.
 * -------------------------------------------------------------------------*/
struct DashConfig {
  uint8_t   cols;
  uint8_t   rows;
  uint16_t  pollMs;      /* how often the browser asks for values            */

  /* Which BU_ node of that bus's frame map this logger IS, or "" for no role.
   *
   * A .dbc states who transmits each message but never which of those nodes
   * is the box running this firmware, and that one missing fact is the whole
   * difference between a reading and a command. With a role set, Fill puts
   * what this node sends on the Send tab and everything else on the
   * dashboard. With no role - the honest answer whenever the logger is just
   * listening to a working machine - both offer everything.
   *
   * ONE PER BUS, indexed like everything else here: 0 = CAN1, 1 = CAN2. Not
   * one shared answer, because the two buses have their own frame maps and so
   * their own BU_ node lists: a name that identifies this logger on the
   * diagnostic bus usually does not appear in the powertrain bus's file at
   * all, and the logger is very often a NODE on one bus while being a pure
   * listener on the other. One shared role forced those two situations to give
   * the same answer, and could not even be read: the button said "Role:
   * Tester" without saying which bus that was about.
   *
   * Authoring only. The firmware never filters on it: a frame that arrives is
   * recorded whoever the file says sends it, and a frame that is sent is
   * built from the frame map alone. */
  char      role[CAN_BUSES][DASH_ROLE_MAX];

  DashCell  cell[DASH_MAX_CELLS];
  TxCommand tx[TX_MAX_COMMANDS];
};

/* The live configuration.
 *
 * A REFERENCE to a heap block, not a static object. It is nearly six kilobytes
 * and the ESP32's static data segment is the tightest thing in this build - the
 * first version of the dashboard overflowed `dram0_0_seg` outright. The heap is
 * the rest of the same DRAM and has room to spare, so putting it there is what
 * makes room for a useful number of cells and sendable values rather than a
 * token few. Allocated once at start-up and never freed. */
extern DashConfig &g_dash;

/* Empties the configuration to a sane, empty grid. Always call before feeding
 * a file. */
void dashReset(DashConfig &c);

/* Number of cells the current grid actually shows. */
static inline uint8_t dashCellCount(const DashConfig &c) {
  const uint16_t n = (uint16_t)c.cols * c.rows;
  return (uint8_t)(n > DASH_MAX_CELLS ? DASH_MAX_CELLS : n);
}

/* Feeds one line. The buffer is tokenised in place, so pass a mutable copy.
 * Returns false only when a line was recognised and then failed to parse. */
bool dashParseLine(DashConfig &c, char *line);

/* Parses a whole config. Convenience over dashParseLine for a buffer already
 * in RAM - the boot path streams the file line by line instead. Returns the
 * number of lines that failed. */
uint16_t dashParse(DashConfig &c, const char *text, size_t len);

/* Writes the configuration back out. The output is stable - same config, same
 * bytes - because the boot rule compares a hash of it against the card. */
size_t dashSerialize(const DashConfig &c, char *out, size_t cap);

/* The same document, one window at a time, so the web server never has to
 * hold all of it in one allocation. `skip` bytes are passed over, at most
 * `cap`-1 are written, and the exact total length comes back through
 * `total` - so one pass gives both the slice and its Content-Length. Pass
 * out = nullptr to measure only. */
size_t dashSerializeWindow(const DashConfig &c, char *out, size_t cap,
                           size_t skip, size_t *total);

/* Resolves every "Message.Signal" against the frame map, filling in the cached
 * indices. Call after the DBC is loaded and after any config change. Returns
 * how many references could not be found, which the dashboard shows rather
 * than hiding - a cell pointing at a signal this DBC does not have is the
 * normal result of swapping cards, and the user needs to see it. */
/* The signal this value's manual override names as its message's selector.
 *
 * -1 when there is no override, when the value names no message, or when the
 * map has no signal of that name in it - the last of which is how an override
 * written against one frame map stops being obeyed under another. A message the
 * map ALREADY declares multiplexed also returns -1: the file wins, because the
 * file is the better place to say it and two answers would be one too many. */
int16_t txOverrideSelector(const TxCommand &t, const DbcDb &db);

uint16_t dashResolve(DashConfig &c, const DbcDb *db);

/* Throw away every cell and every setpoint the frame map cannot account for,
 * and close the gaps they leave. Returns how many went.
 *
 * NOT what happens at boot. There, a cell whose signal is missing is kept and
 * drawn as unresolvable, because the usual reason is a card with no DBC on it
 * or a file that failed to parse - and silently destroying a layout somebody
 * built at a desk because the card was in the other pocket is unforgivable.
 *
 * This is for the other case: somebody has DELIBERATELY loaded a different
 * frame map. Then the old cells are not "temporarily unresolvable", they are
 * about a bus this logger is no longer looking at, and keeping them is what
 * turns a fresh start into a screen of unknowns. It also breaks things
 * quietly: values from a multiplexed message stop being recognised as a set
 * once the message is gone from the map, so they can be deleted one at a time
 * - which is precisely the half-described command the grouping exists to
 * prevent. */
uint16_t dashDropUnresolved(DashConfig &c, const DbcDb *db);

/* FNV-1a over the serialised text. Used only to notice that /dash.cfg was
 * edited outside the logger; it is not a checksum against corruption. */
uint32_t dashHash(const char *text, size_t len);

const char *dashWidgetName(uint8_t w);
int8_t      dashWidgetId(const char *name);   /* -1 when unknown */

const char *dashInputName(uint8_t style);
int8_t      dashInputId(const char *name);    /* -1 when unknown */
