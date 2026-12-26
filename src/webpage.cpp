#include "webpage.h"

/* ==========================================================================
 *  PART 1 - the document head and the whole stylesheet.
 *
 *  Dark by default because this is read in a cab, in a workshop, or outdoors
 *  at night, and a white page at 2 a.m. next to a machine is genuinely worse.
 *  The palette is the one the diagnostics view already used.
 * ======================================================================== */
static const char PAGE_1[] PROGMEM = R"HTML(<!doctype html>
<html lang="en"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>Dual CAN Logger</title>
<style>
:root{
  --bg:#0e1116; --panel:#171c24; --line:#252c38; --txt:#e8edf5; --dim:#8b97a8;
  --ok:#22c55e; --warn:#f59e0b; --bad:#ef4444; --acc:#3b82f6;
  --track:#222b38; --sunk:#0d1219;
  --tt:180ms;                 /* needle travel: set from the poll interval */
}
*{box-sizing:border-box}
/* The UA rule for [hidden] is display:none at zero specificity, so any class
   that sets display beats it - which is exactly what .bar{display:flex} did to
   the customize toolbar. Say it once, loudly, rather than remembering to add
   a [hidden] variant to every component. */
[hidden]{display:none !important}
body{margin:0;background:var(--bg);color:var(--txt);
  font:16px/1.45 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif;
  padding:14px;padding-bottom:32px;-webkit-text-size-adjust:100%}
h1{font-size:19px;margin:0;letter-spacing:.2px;white-space:nowrap}
header{display:flex;align-items:center;gap:12px;flex-wrap:wrap;margin-bottom:14px}
#conn{margin-left:auto;font-size:13px;color:var(--dim)}
/* Header controls, on every tab: the frame map, who this logger is, and the
   setup file are none of them a dashboard thing or a sending thing. */
.hchips{display:contents}   /* a row of its own on phones only */
.hbtn{width:auto;margin:0;padding:9px 14px;background:transparent;font-size:13px;
  font-weight:500;border:1px solid var(--line);color:var(--dim)}
.hbtn:hover{border-color:var(--acc);color:var(--txt)}
/* An answered role is worth seeing without reading it, because the wrong one
   quietly fills the wrong half of the frame map into the wrong screen. */
.hbtn.set{border-color:var(--acc);color:var(--txt)}
/* The web-UI badge. Green and red rather than a word alone, so the
   state is readable without reading - it sits in a header that is
   scanned, not studied. */
.hbtn.good{border-color:var(--ok);color:var(--ok)}
.hbtn.bad{border-color:var(--bad);color:var(--bad)}
#rolelist button{width:100%;margin:0 0 8px;text-align:left}
#rolelist button.pri{background:var(--acc);border-color:var(--acc);color:#fff}
.card{background:var(--panel);border:1px solid var(--line);border-radius:14px;padding:16px}
.card h2{font-size:12px;letter-spacing:.14em;text-transform:uppercase;
  color:var(--dim);margin:0 0 10px;font-weight:600}
.grid{display:grid;gap:12px;grid-template-columns:repeat(auto-fit,minmax(240px,1fr))}
.grid5{grid-template-columns:repeat(auto-fit,minmax(215px,1fr))}
.ctl{margin-top:12px;grid-template-columns:repeat(auto-fit,minmax(280px,1fr))}
.sub{font-size:13px;color:var(--dim);margin-top:5px}
.foot{color:var(--dim);font-size:12px;margin-top:12px;text-align:center}
/* A button with no class of its own still has to look like part of this page.
   Without this it fell back to the browser's default chrome - a pale slab -
   which is what "Add an option" and "Send this frame" were. */
button{font:inherit;font-weight:650;border:1px solid var(--line);border-radius:11px;
  padding:14px 22px;background:var(--sunk);color:var(--txt);cursor:pointer;
  width:100%;margin-top:12px;letter-spacing:.02em}
button:hover{border-color:var(--acc)}
button:active{transform:translateY(1px)}
button:disabled{opacity:.4;cursor:not-allowed;transform:none}
.start{background:var(--ok);border-color:var(--ok);color:#fff}
.stop{background:var(--bad);border-color:var(--bad);color:#fff}
.sheetbox > button.pri, .card > button.pri, section button.pri{
  background:var(--acc);border-color:var(--acc);color:#fff}
button.reboot{background:transparent;border:1px solid var(--line);color:var(--dim);
  font-weight:500}
button.reboot:hover{border-color:var(--bad);color:var(--bad)}

/* ---- tabs. Only the visible one is polled, which is most of the reason the
       page costs the logger less than the old single view did. ---- */
.tabs{display:flex;gap:2px;background:var(--sunk);border:1px solid var(--line);
  border-radius:12px;padding:3px}
.tabs button{width:auto;margin:0;padding:8px 14px;background:transparent;
  color:var(--dim);border-radius:9px;font-size:13px}
.tabs button.on{background:var(--panel);color:var(--txt)}
.tabs button .pip{display:inline-block;width:6px;height:6px;border-radius:50%;
  background:var(--bad);margin-left:6px;vertical-align:middle;visibility:hidden}
.tabs button.alert .pip{visibility:visible}

/* ---- the dashboard grid ---------------------------------------------- *
   The column count is the user's, right up to the point where honouring it
   would make every cell unreadable. A four-across layout designed at a desk is
   four illegible slivers on the phone that is actually in the cab, so below
   820px it collapses to two and below 420px to one.                        */
/* grid-auto-rows:1fr rather than a number: with the grid's own height left
   to the content, every 1fr row resolves to the tallest row's content, so a
   row of gauges and a row of numbers come out the same height without any
   figure here having to be kept in step with the widgets. */
.dgrid{display:grid;gap:10px;grid-auto-rows:1fr;
  grid-template-columns:repeat(var(--cols,4),minmax(0,1fr))}
@media(max-width:820px){.dgrid{grid-template-columns:repeat(2,minmax(0,1fr))}}

.cell{background:var(--panel);border:1px solid var(--line);border-radius:14px;
  padding:10px 8px 10px;display:flex;flex-direction:column;align-items:center;
  min-height:158px;position:relative;overflow:hidden;touch-action:manipulation}
.cell .cname{font-size:10.5px;letter-spacing:.12em;text-transform:uppercase;
  color:var(--dim);font-weight:600;text-align:center;width:100%;
  white-space:nowrap;overflow:hidden;text-overflow:ellipsis;padding:0 22px}
.cell .gfx{flex:1;min-height:0;width:100%;display:flex;align-items:center;
  justify-content:center;padding:4px 0}
.cell svg{width:100%;height:100%;max-height:118px;display:block;overflow:visible}
.cell .cval{font-size:23px;font-weight:650;font-variant-numeric:tabular-nums;
  line-height:1.05;letter-spacing:-.01em}
.cell .cval.big{font-size:34px}
.cell .cunit{font-size:11.5px;color:var(--dim);margin-top:2px}
/* A cell with no drawing is only a number, and the empty .gfx above it was
   pushing that number onto the floor of the cell. A matching space below
   puts it in the middle, where the needle of a gauge would be. */
.cell.plain::after{content:'';flex:1;min-height:0}
.cell.stale{opacity:.42}
.cell.stale .cval{color:var(--dim)}
.v-ok{color:var(--txt)} .v-warn{color:var(--warn)} .v-bad{color:var(--bad)}
.cell.miss{border-color:rgba(245,158,11,.55)}
.cell .why{font-size:11px;color:var(--warn);text-align:center;padding:0 6px}

/* a state pill, for signals whose value is a name rather than a number */
.pill{padding:9px 18px;border-radius:11px;font-size:19px;font-weight:650;
  letter-spacing:.02em;background:var(--track);color:var(--txt);text-align:center;
  max-width:100%;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.pill.p-ok{background:rgba(34,197,94,.16);color:var(--ok)}
.pill.p-warn{background:rgba(245,158,11,.16);color:var(--warn)}
.pill.p-bad{background:rgba(239,68,68,.16);color:var(--bad)}
.pill.p-acc{background:rgba(59,130,246,.16);color:var(--acc)}

/* ---- customize mode ---- */
.bar{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin-bottom:12px}
.bar button{width:auto;margin:0;padding:10px 15px;font-size:13.5px;
  background:var(--sunk);border:1px solid var(--line);color:var(--txt)}
.bar button.pri{background:var(--acc);border-color:var(--acc)}
.bar button.warn{color:var(--bad);border-color:rgba(239,68,68,.4)}
.bar .spacer{flex:1}
.step{display:flex;align-items:center;gap:6px;background:var(--sunk);
  border:1px solid var(--line);border-radius:11px;padding:4px 6px}
.step span{font-size:11px;letter-spacing:.1em;text-transform:uppercase;
  color:var(--dim);font-weight:600;padding:0 4px}
.step b{font-variant-numeric:tabular-nums;min-width:16px;text-align:center;
  font-size:14px}
/* The bus badge on a dashboard cell. Small, dim and out of the way: it answers
   "which wire is this" when asked, and does not compete with the value. */
.cell .cbus{position:absolute;top:6px;left:8px;font-size:10px;letter-spacing:.4px;
            color:var(--dim);text-transform:uppercase}

/* Bus selectors. Wider than a stepper button because they carry a word, and
   the selected one is filled so "which bus am I looking at" survives a glance
   from arm's length - which is how this page is usually read. */
/* `.step button` sets a 28px square for the +/- steppers, and it is the more
   specific selector, so these have to say `.step .bussel` to win. Written that
   way rather than moving them out of `.step` because the row spacing and
   alignment are exactly what a stepper row already gives. */
.bussel, .step .bussel{
  width:auto;padding:0 14px;height:28px;border-radius:8px;
  font:inherit;font-size:13px;font-weight:500;line-height:26px;
  white-space:nowrap;cursor:pointer;
  border:1px solid var(--line);background:var(--panel);color:var(--txt)}
.bussel + .bussel, .step .bussel + .bussel{margin-left:6px}
.bussel.on, .step .bussel.on{
  background:var(--acc);border-color:var(--acc);color:#08111f;font-weight:600}
.step button{width:28px;height:28px;padding:0;margin:0;border-radius:8px;
  font-size:16px;line-height:1;background:var(--panel)}

.cell .tools{position:absolute;top:6px;right:6px;display:none;gap:4px;z-index:3}
.edit .cell .tools{display:flex}
.cell .tools button{width:26px;height:26px;padding:0;margin:0;border-radius:8px;
  background:var(--sunk);border:1px solid var(--line);color:var(--dim);
  font-size:13px;font-weight:400;line-height:1}
.cell .tools button:hover{color:var(--txt);border-color:var(--acc)}
.edit .cell{cursor:grab;user-select:none;-webkit-user-select:none}
.edit .cell.slot{touch-action:none}
.cell.empty{border-style:dashed;color:var(--dim);align-items:center;
  justify-content:center;cursor:pointer;font-size:13px;gap:6px}
.cell.empty:hover{border-color:var(--acc);color:var(--txt)}
.cell.lift{opacity:.22}
.cell.over{outline:2px dashed var(--acc);outline-offset:-5px}
#ghost{position:fixed;z-index:60;pointer-events:none;opacity:.92;
  transform:translate(-50%,-50%);box-shadow:0 16px 36px rgba(0,0,0,.55);
  border-color:var(--acc)}
.hint{color:var(--dim);font-size:14px;text-align:center;padding:38px 16px;
  border:1px dashed var(--line);border-radius:14px;line-height:1.7}
.hint b{color:var(--txt);font-weight:650}

/* ---- the cell editor ---- */
.sheet{position:fixed;inset:0;background:rgba(4,7,11,.74);z-index:70;
  display:none;align-items:center;justify-content:center;padding:14px}
.sheet.on{display:flex}
.sheetbox{background:var(--panel);border:1px solid var(--line);border-radius:16px;
  width:min(780px,100%);max-height:94vh;overflow:auto;padding:18px}
.sheetbox h3{margin:0 0 14px;font-size:16px;font-weight:650}
.sheetbox h4{margin:16px 0 8px;font-size:11px;letter-spacing:.13em;
  text-transform:uppercase;color:var(--dim);font-weight:600}
.preview{display:flex;justify-content:center;background:var(--sunk);
  border:1px solid var(--line);border-radius:12px;padding:10px;margin-bottom:4px}
.preview .cell{background:transparent;border:0;min-height:170px;width:220px}
.wpick{display:grid;grid-template-columns:repeat(auto-fill,minmax(76px,1fr));gap:8px}
.wpick button{margin:0;padding:7px 3px 5px;background:var(--sunk);
  border:1px solid var(--line);color:var(--dim);border-radius:10px;font-size:9.5px;
  font-weight:600;letter-spacing:.05em;text-transform:uppercase;width:auto;
  display:flex;flex-direction:column;align-items:center;gap:3px}
.wpick button.on{border-color:var(--acc);color:var(--txt);background:#101826}
.wpick svg{width:100%;height:30px}
.slist{max-height:236px;overflow:auto;border:1px solid var(--line);
  border-radius:11px;background:var(--sunk)}
.slist .row{padding:8px 11px;border-bottom:1px solid #1b212b;cursor:pointer;
  display:flex;gap:10px;align-items:baseline}
.slist .row:last-child{border-bottom:0}
.slist .row:hover{background:#141b26}
.slist .row.on{background:#16233a}
.slist .sn{flex:1;font-size:14px;overflow:hidden;text-overflow:ellipsis;
  white-space:nowrap}
.slist .sm{font-size:11px;color:var(--dim);flex:none}
.slist .sv{font-variant-numeric:tabular-nums;font-size:13px;color:var(--acc);
  flex:none}
.slist .none{padding:14px;color:var(--dim);font-size:13px;text-align:center}
.fields{display:grid;grid-template-columns:repeat(auto-fit,minmax(118px,1fr));
  gap:10px}
label{display:block;font-size:10.5px;letter-spacing:.1em;text-transform:uppercase;
  color:var(--dim);margin-bottom:5px;font-weight:600}
input,select,textarea{width:100%;background:var(--sunk);border:1px solid var(--line);
  color:var(--txt);border-radius:9px;padding:9px 11px;font:inherit;font-size:14px}
input:focus,select:focus,textarea:focus{outline:0;border-color:var(--acc)}
input[type=checkbox]{width:auto;accent-color:var(--acc)}
.chk{display:flex;align-items:center;gap:8px;font-size:13px;color:var(--dim);
  margin-top:8px}
.chk label{margin:0;text-transform:none;letter-spacing:0;font-size:13px;
  color:var(--txt);font-weight:400}
.acts{display:flex;gap:8px;margin-top:18px;flex-wrap:wrap}
.acts button{width:auto;margin:0;flex:1;min-width:110px;background:var(--sunk);
  border:1px solid var(--line)}
.acts button.pri{background:var(--acc);border-color:var(--acc);flex:2}
.acts button.warn{color:var(--bad);border-color:rgba(239,68,68,.4);flex:0 0 auto}

/* ---- send ----
   The arm control is a button and nothing cleverer. It was a toggle switch to
   begin with, which read as a setting rather than as an action, and a
   press-and-hold after that, which was simply annoying. What it has to be is
   unmissable, deliberate, and separate from the Send buttons themselves - and
   a big button that changes the whole card when it is on does that. */
/* Fixed to the viewport rather than sticky in the flow: nothing moves when it
   appears, which matters when it appears while somebody is reaching for a
   Send button. */
.armstick{position:fixed;left:0;right:0;top:0;z-index:60;
  display:flex;align-items:center;gap:10px;padding:10px 16px;
  background:rgba(12,16,22,.94);border-bottom:1px solid var(--line);
  backdrop-filter:blur(8px);
  transform:translateY(-101%);transition:transform .18s ease-out}
.armstick.on{transform:none}
.armstick b{font-size:13px;letter-spacing:.1em}
.armstick .sub{margin:0;font-size:12px}
.armstick button{width:auto;margin:0;padding:9px 16px;font-size:13px}
.armstick.live{border-bottom-color:var(--bad);
  background:linear-gradient(180deg,rgba(239,68,68,.16),rgba(12,16,22,.94))}
.armstick.live b{color:var(--bad)}
.armstick.live button{background:transparent;border:1px solid var(--bad);
  color:var(--bad)}
.armstick .dot{background:var(--dim)}
.armstick.live .dot{background:var(--bad)}
@media(max-width:560px){.armstick .sub{display:none}}

#armcard{transition:border-color .25s,background .25s}
#armcard.on{border-color:var(--bad);background:linear-gradient(
  180deg,rgba(239,68,68,.10),rgba(239,68,68,.02))}
.armhead{display:flex;align-items:center;gap:14px;flex-wrap:wrap}
.armhead .txt{flex:1;min-width:150px}
.armstate{font-size:21px;font-weight:700;letter-spacing:.02em;line-height:1.2}
#armcard.on .armstate{color:var(--bad)}
#armbtn{width:auto;margin:0;padding:15px 30px;background:var(--acc);
  font-size:15px;white-space:nowrap}
#armcard.on #armbtn{background:transparent;border:1px solid var(--bad);
  color:var(--bad)}
.armbar{height:4px;border-radius:2px;background:var(--sunk);margin-top:14px;
  overflow:hidden;display:none}
#armcard.on .armbar{display:block}
.armbar span{display:block;height:100%;background:var(--bad);width:100%;
  transition:width 1s linear}

.sendrow{display:flex;align-items:center;gap:10px;padding:13px 0;
  border-bottom:1px solid #1b212b;flex-wrap:wrap}
.sendrow:last-child{border-bottom:0}

/* A frame that only means anything whole, drawn as one thing. The box is the
   point: it is what tells somebody that pressing Send moves all of these. */
.sendgroup{border:1px solid var(--line);border-radius:12px;padding:4px 14px 14px;
  margin:12px 0;background:var(--sunk)}
.sendgroup .ghead{display:flex;align-items:baseline;gap:10px;flex-wrap:wrap;
  padding:11px 0 4px}
.sendgroup .ghead b{font-size:13px;letter-spacing:.08em;text-transform:uppercase}
.sendgroup .ghead span{font-size:12px;color:var(--dim)}
/* The group's own Remove, in the editor. Compact and pushed to the right, like
   the one on each card - left at full width it reads as the group's main
   action, which on a screen full of values it very much is not. */
.sendgroup .ghead button{width:auto;margin:0 0 0 auto;padding:7px 12px;
  font-size:12px;color:var(--bad);border-color:transparent;background:transparent}
.sendgroup .ghead button:hover{border-color:var(--bad)}
/* Editor groups only: let the explanation take the space it needs so the button
   stays on the first line with the name, instead of being pushed to a third. */
.txgroup .ghead{align-items:center}
.txgroup .ghead span{flex:1 1 240px}
/* A message that holds several frames. The outer box is only a container, so it
   is drawn flatter than the frames inside it - otherwise two nested boxes of
   equal weight read as two separate things to press. */
.msgbox{background:transparent;border-style:dashed}
.msgbox > .sendgroup{margin:8px 0;background:var(--sunk);border-style:solid}
.msgbox > .ghead b{color:var(--acc)}
/* Naming the selector by hand: a control on the message, not on a frame. */
.muxctl{display:flex;align-items:center;gap:8px;margin:0 0 0 auto}
.muxctl select{width:auto;padding:6px 10px;font-size:12px}
.muxctl .sub{font-size:12px;color:var(--dim)}
.muxctl button{width:auto;margin:0;padding:7px 12px;font-size:12px}
/* Send takes the room; Reset only undoes typing, so it sits beside it at the
   width of its own label rather than claiming a row of its own. */
.gacts{display:flex;gap:10px;align-items:stretch;margin-top:12px}
.gacts > button{margin:0}
.gacts > button.pri{flex:1 1 auto}
.gacts > button.quiet{flex:0 0 auto;width:auto;padding:0 18px;font-size:13px;
  color:var(--dim);background:transparent}
.gacts > button.quiet:hover{color:var(--fg);border-color:var(--dim)}
.sendgroup .sendrow{border-bottom:1px dashed #1b212b}
.sendgroup .sendrow:last-of-type{border-bottom:0}
.sendrow .lbl em{font-style:normal;color:var(--acc)}
.sendrow .lbl{flex:1 1 150px;min-width:130px;font-size:14.5px;font-weight:600}
.sendrow .lbl small{display:block;font-weight:400;font-size:11.5px;
  color:var(--dim);font-variant-numeric:tabular-nums}
.sendrow .inp{flex:1 1 210px;display:flex;align-items:center;gap:9px;min-width:0}
.sendrow input[type=number]{width:110px;flex:none;text-align:right;
  font-variant-numeric:tabular-nums}
.sendrow input[type=range]{flex:1;min-width:110px;accent-color:var(--acc);
  padding:0;background:transparent;border:0}
.sendrow select{flex:1;min-width:120px}
.sendrow .u{font-size:12px;color:var(--dim);min-width:30px}
/* The browser's own number spinner is two arrows a few pixels tall, and on a
   phone it is not there at all. This is a value somebody may be nudging while
   standing next to a machine, so it gets buttons that can be hit. */
.stepper{display:flex;align-items:stretch;gap:0;flex:none}
.stepper input[type=number]{width:96px;text-align:center;border-radius:0;
  border-left:0;border-right:0;position:relative;z-index:1}
.stepper input[type=number]::-webkit-outer-spin-button,
.stepper input[type=number]::-webkit-inner-spin-button{-webkit-appearance:none;
  margin:0}
.stepper input[type=number]{-moz-appearance:textfield}
/* Quiet, like the box between them: these change what is in the input, they do
   not send it, and a blue button next to Send would read as a second Send. */
.stepper button, .sendrow .stepper button{width:40px;flex:none;margin:0;
  padding:0;font-size:18px;font-weight:600;line-height:1;color:var(--dim);
  background:var(--sunk);border:1px solid var(--line)}
.stepper button:first-child{border-radius:10px 0 0 10px}
.stepper button:last-child{border-radius:0 10px 10px 0}
.stepper button:hover:not(:disabled){color:var(--txt);border-color:var(--acc);
  z-index:2}
.sendrow .rv{font-variant-numeric:tabular-nums;font-weight:650;min-width:64px;
  text-align:right;font-size:15px}
.sendrow button{width:auto;margin:0;padding:11px 20px;font-size:13.5px;
  background:var(--acc);flex:none}
.sendrow button.cyc{background:var(--sunk);border:1px solid var(--line);
  color:var(--dim);padding:11px 15px}
.sendrow button.cyc.on{background:rgba(239,68,68,.18);border-color:var(--bad);
  color:var(--bad)}

/* two-state input: two buttons, not a switch - the labels stay visible */
.seg{display:flex;gap:3px;background:var(--sunk);border:1px solid var(--line);
  border-radius:10px;padding:3px;flex:1;min-width:130px}
.seg button{flex:1;width:auto;margin:0;padding:9px 10px;background:transparent;
  color:var(--dim);border-radius:7px;font-size:13px}
.seg button.on{background:var(--acc);color:#fff}

/* the option-list editor in the set-up sheet */
.opts{display:flex;flex-direction:column;gap:6px;margin-top:8px}
.optrow{display:flex;gap:6px;align-items:center}
.optrow input:first-child{width:92px;flex:none}
.optrow button{width:34px;flex:none;margin:0;padding:9px 0;background:var(--sunk);
  border:1px solid var(--line);color:var(--dim);font-weight:400}
.txcard{background:var(--sunk);border:1px solid var(--line);border-radius:12px;
  padding:14px;margin-bottom:10px}
.txcard .head{display:flex;align-items:center;gap:10px;margin-bottom:10px}
.txcard .head b{flex:1;font-size:14px}
.txcard .head button{width:auto;margin:0;padding:7px 12px;font-size:12px;
  background:transparent;border:1px solid var(--line);color:var(--bad)}
.sendrow{display:flex;align-items:center;gap:10px;padding:12px 0;
  border-bottom:1px solid #1b212b;flex-wrap:wrap}
.sendrow:last-child{border-bottom:0}
.sendrow .lbl{flex:1;min-width:130px;font-size:14.5px;font-weight:600}
.sendrow .lbl small{display:block;font-weight:400;font-size:11.5px;
  color:var(--dim);font-variant-numeric:tabular-nums}
.sendrow input{width:118px;flex:none;text-align:right;
  font-variant-numeric:tabular-nums}
.sendrow .u{font-size:12px;color:var(--dim);min-width:34px}
.sendrow button{width:auto;margin:0;padding:10px 18px;font-size:13.5px;
  background:var(--acc)}
.sendrow button.cyc{background:var(--sunk);border:1px solid var(--line);
  color:var(--dim)}
.sendrow button.cyc.on{background:rgba(239,68,68,.18);border-color:var(--bad);
  color:var(--bad)}
.warnbox{background:rgba(245,158,11,.09);border:1px solid rgba(245,158,11,.35);
  border-radius:11px;padding:12px 14px;font-size:13px;line-height:1.6;
  color:#f5d9a8;margin-bottom:14px}
.warnbox b{color:var(--warn)}
/* Sensor tab */
.skinfo{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px}
.skinfo div{background:var(--sunk);border:1px solid var(--line);border-radius:10px;padding:8px 10px}
.skinfo span{display:block;font-size:10.5px;letter-spacing:.1em;text-transform:uppercase;color:var(--dim)}
.skinfo b{font-variant-numeric:tabular-nums;font-weight:600}
.skmsg{border:1px solid var(--line);border-radius:12px;padding:12px;margin-bottom:10px}
.skmsg.off{opacity:.55}
.skhead{display:flex;flex-wrap:wrap;gap:10px;align-items:center;margin-bottom:8px}
.skhead b{font-size:15px}
.skhead .sub{margin:0}
.skhead select{width:auto;padding:6px 8px}
.skchips{display:flex;flex-wrap:wrap;gap:6px;margin-bottom:8px}
.skchip{display:inline-flex;align-items:center;gap:6px;background:var(--sunk);
  border:1px solid var(--line);border-radius:999px;padding:4px 6px 4px 11px;font-size:13px}
.skchip i{font-style:normal;color:var(--dim);font-size:11px}
.skchip button{width:22px;height:22px;padding:0;margin:0;border-radius:50%;
  background:transparent;color:var(--dim);font-size:13px;line-height:1}
.skchip button:hover{color:var(--bad);border-color:var(--bad)}
.skbytes{font-variant-numeric:tabular-nums}
.skbytes.full{color:var(--warn)}

/* ---- toasts ---- */
#toasts{position:fixed;left:50%;bottom:18px;transform:translateX(-50%);z-index:80;
  display:flex;flex-direction:column;gap:8px;align-items:center;
  pointer-events:none;width:min(460px,92vw)}
.toast{background:var(--panel);border:1px solid var(--line);
  border-left:3px solid var(--acc);border-radius:10px;padding:10px 15px;
  font-size:13px;box-shadow:0 10px 28px rgba(0,0,0,.5);width:100%;
  animation:rise .18s ease}
@keyframes rise{from{opacity:0;transform:translateY(8px)}}
.toast.bad{border-left-color:var(--bad)}
.toast.ok{border-left-color:var(--ok)}
.toast b{display:block;font-size:12px;color:var(--dim);font-weight:600;
  letter-spacing:.08em;text-transform:uppercase;margin-bottom:2px}

/* ---- diagnostics, unchanged from the view this page grew out of ---- */
.meter{height:6px;border-radius:3px;background:var(--sunk);margin-top:12px;
  overflow:hidden}
.meter span{display:block;height:100%;width:0;background:var(--ok);
  transition:width .4s ease,background .4s ease}
.state{display:flex;align-items:center;gap:12px}
.dot{width:18px;height:18px;border-radius:50%;flex:none;background:var(--dim);
  box-shadow:0 0 0 4px rgba(255,255,255,.05)}
.dot.ok{background:var(--ok);box-shadow:0 0 0 4px rgba(34,197,94,.18)}
.dot.warn{background:var(--warn);box-shadow:0 0 0 4px rgba(245,158,11,.18)}
.dot.bad{background:var(--bad);box-shadow:0 0 0 4px rgba(239,68,68,.18)}
.dot.rec{animation:pulse 1.2s ease-in-out infinite}
@keyframes pulse{50%{opacity:.35}}
.big{font-size:23px;font-weight:650;line-height:1.15}
.scroll{overflow-x:auto}
table{width:100%;border-collapse:collapse;font-variant-numeric:tabular-nums}
th{font-size:11px;letter-spacing:.1em;text-transform:uppercase;color:var(--dim);
  text-align:left;font-weight:600;padding:6px 8px;border-bottom:1px solid var(--line)}
th.num,td.num{text-align:right;font-variant-numeric:tabular-nums}
table.sig{table-layout:fixed}
table.sig th.c1,table.sig td.c1{width:30%}
table.sig th.c2,table.sig td.c2{width:30%}
table.sig th.c3,table.sig td.c3{width:22%}
table.sig th.c4,table.sig td.c4{width:18%;padding-left:14px}
td.ell{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
td{padding:6px 8px;border-bottom:1px solid #1b212b;font-size:14px}
td.mono{font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace}
tr.un td{color:var(--dim)}
#term{background:#080b0f;border:1px solid var(--line);border-radius:12px;
  margin-top:12px;height:290px;overflow:auto;padding:11px 13px;
  font:12.5px/1.55 ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;
  color:#a8b6c8;white-space:pre-wrap;word-break:break-word}
#term div.W{color:var(--warn)} #term div.E{color:var(--bad)}
#term div.I{color:#cfe0f5}
/* ---- PHONE (<= 560px) -------------------------------------------------
   Last in the sheet on purpose: these override rules of equal specificity
   that come earlier, and an earlier block silently loses to them.
   Goal: the values, not the chrome. Three columns of compact cells sized to
   their content instead of rows stretched to the tallest cell, the health
   tiles as one short strip, the header as small chips. */
@media(max-width:560px){
  body{padding:8px;padding-bottom:24px}
  header{gap:6px;margin-bottom:8px}
  h1{font-size:15px;order:0}
  #conn{font-size:10.5px;order:1}
  .tabs{flex:1 1 100%;order:2}
  .tabs button{flex:1;padding:6px 2px;font-size:12.5px}
  /* the setup buttons: one row that scrolls sideways, not three rows */
  .hchips{display:flex;gap:5px;flex:1 1 100%;order:3;overflow-x:auto;
    scrollbar-width:none;-webkit-overflow-scrolling:touch}
  .hchips::-webkit-scrollbar{display:none}
  .hbtn{padding:4px 8px;font-size:11px;border-radius:8px;white-space:nowrap;flex:none}
  /* health: one strip of five - the dot carries the state, the word names it */
  .grid5{grid-template-columns:repeat(5,minmax(0,1fr));gap:4px}
  .grid5 .card{padding:5px 5px 6px;border-radius:8px}
  .grid5 .card h2{font-size:7.5px;letter-spacing:.04em;margin:0 0 3px;
    white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
  .grid5 .state{gap:4px}
  .grid5 .state > div{min-width:0}
  .grid5 .big{font-size:10.5px;line-height:1.15;white-space:nowrap;overflow:hidden;
    text-overflow:ellipsis}
  .grid5 .sub,.grid5 .meter{display:none}
  .grid5 .dot{width:7px;height:7px}
  .grid5 .dot.ok,.grid5 .dot.warn,.grid5 .dot.bad{box-shadow:none}
  .dgrid{grid-template-columns:repeat(4,minmax(0,1fr));gap:5px;grid-auto-rows:auto}
  .dgrid .cell{min-height:0;padding:6px 4px 7px;border-radius:10px}
  .dgrid .cell .cname{font-size:8px;letter-spacing:.02em;line-height:1.2;
    white-space:normal;padding:0 2px;min-height:2.4em;display:-webkit-box;
    -webkit-line-clamp:2;-webkit-box-orient:vertical}
  .dgrid .cell .cbus{position:static;font-size:8px;letter-spacing:.3px;margin:0 0 1px;
    text-align:center}
  .dgrid .cell .gfx{padding:1px 0;flex:none}
  .dgrid .cell svg{max-height:46px}
  .dgrid .cell.plain::after{display:none}
  .dgrid .cell .cval{font-size:14px}
  .dgrid .cell .cval.big{font-size:16px}
  .dgrid .cell .cunit{font-size:9.5px;margin-top:1px}
  .dgrid .cell .pill{padding:3px 5px;font-size:10.5px;border-radius:8px}
  #viewbar{margin-top:8px !important;margin-bottom:6px;flex-wrap:nowrap;gap:8px}
  #customize{padding:5px 10px;font-size:11.5px;border-radius:8px;flex:none}
  #dashnote{font-size:10.5px;margin:0;min-width:0;white-space:nowrap;overflow:hidden;
    text-overflow:ellipsis}
  .grid5 .big{font-size:10px;letter-spacing:-.01em}
  table{display:block;overflow-x:auto}
  /* v2.1.54: the page can never be wider than the phone. An iPhone showed it
     shifted sideways with the first column cut off; nothing in the preview
     overflows, so this makes it impossible rather than guessing which live
     value did it. Each cell and header part is clipped to its own box. */
  html,body{overflow-x:hidden;max-width:100%}
  header > *, .tabs button, .dgrid .cell{min-width:0}
  .dgrid .cell{overflow:hidden}
  #toasts{max-width:calc(100vw - 16px)}
  /* the health strip: tap a tile for the line its .sub would show */
  .grid5 .card{cursor:pointer}
  .grid5 .card.sel{border-color:var(--acc)}
  #sharelogs{padding:5px 10px;font-size:11.5px;border-radius:8px;flex:none}
}
#hdet{margin-top:6px;padding:8px 10px;font-size:12px}
#hdet h2{margin:0 0 4px;font-size:10px}
#hdet .sub{margin:0;font-size:12px;color:var(--txt);white-space:normal}
#sharelogs{width:auto;margin:0}
#shprog{margin-top:10px;padding:10px 12px}
#shprog .shrow{display:flex;align-items:center;gap:10px;font-size:13px}
#shprog .shrow .sub{flex:1;margin:0;text-align:right}
#shp_cancel{width:auto;margin:0;padding:4px 10px;font-size:12px;background:transparent;color:var(--dim)}
#shprog .shbar{height:10px;margin:8px 0 6px;border-radius:6px;background:var(--line);overflow:hidden}
#shp_bar{display:block;height:100%;width:0;background:var(--acc);border-radius:6px;transition:width .4s}
#shprog.zip #shp_bar{width:100%!important;animation:shpulse 1s ease-in-out infinite alternate}
@keyframes shpulse{from{opacity:.45}to{opacity:1}}
#shp_s{margin:0;font-size:11.5px}
@media(max-width:340px){.dgrid{grid-template-columns:repeat(2,minmax(0,1fr))}}
</style></head><body>
)HTML";

/* ==========================================================================
 *  PART 2 - the markup.
 *
 *  Four views behind one set of tabs, arranged around WHEN each is used:
 *
 *    Dashboard  on the machine. Is the logger healthy, what is the bus doing
 *               in the terms this operator chose, and start/stop.
 *    Bus        when something is wrong or the frame map is being worked out:
 *               the raw identifiers and every decoded signal as text.
 *    Send       writing a value back.
 *    Log        what the logger has been saying.
 *
 *  The Dashboard deliberately carries the health tiles and the recording
 *  controls as well as the custom grid, because those three things are what
 *  somebody standing at the machine needs, and making them switch tabs to find
 *  out whether the card is still being written to would be absurd.
 * ======================================================================== */
static const char PAGE_2[] PROGMEM = R"HTML(
<header>
  <h1>Dual CAN Logger</h1>
  <div class="tabs" id="tabs">
    <button data-tab="dash" class="on">Dashboard</button>
    <button data-tab="bus">Bus</button>
    <button data-tab="send">Send</button>
    <button data-tab="sdo">SDO</button>
    <button data-tab="log">Log</button>
  </div>
  <!-- One button per bus, rather than one that follows whichever controller
       some other tab happens to be showing. Uploading replaces THAT bus's
       frame map and drops every dashboard cell the new map cannot account
       for, so the target has to be readable at the moment of the click - not
       inferred from the state of a tab the reader may not have opened. -->
  <div class="hchips">
  <button class="hbtn dbcbtn" data-bus="1">Frame map: CAN 1</button>
  <button class="hbtn dbcbtn" data-bus="2">Frame map: CAN 2</button>
  <button id="rolebtn"  class="hbtn">Role: none</button>
  <button id="setupbtn" class="hbtn">Setup file</button>
  <!-- Whether this frame map leaves the logger able to SERVE this page while
       it records. It belongs in the header, next to the button that loads the
       map, because it is a consequence of that map and of nothing else the
       reader does - and because it was previously printed only to the terminal
       that launched the tool, where the person laying out a dashboard in a
       browser never saw it. -->
  <button id="webbtn" class="hbtn">Web UI: &mdash;</button>
  </div>
  <span id="conn">connecting...</span>
</header>

<!-- ==================== DASHBOARD ==================== -->
<section id="v_dash">

  <!-- health first: this is what a logger is judged on -->
  <div class="grid grid5">
    <div class="card"><h2>SD Card</h2>
      <div class="state"><span class="dot" id="d_sd"></span>
        <div><div class="big" id="t_sd">--</div><div class="sub" id="s_sd"></div></div></div>
    </div>
    <!-- One card per controller. Deliberately NOT merged into a single "Bus"
         card: the failure worth catching is asymmetric - one bus deaf while
         the other is fine - and an averaged figure is exactly the thing that
         would hide it. Frame rate, interrupt health and load are all per bus,
         so they live together here. -->
    <div class="card"><h2>CAN 1</h2>
      <div class="state"><span class="dot" id="d_c1"></span>
        <div><div class="big" id="t_c1">--</div><div class="sub" id="s_c1"></div></div></div>
      <div class="meter"><span id="bar_c1"></span></div>
    </div>
    <div class="card"><h2>CAN 2</h2>
      <div class="state"><span class="dot" id="d_c2"></span>
        <div><div class="big" id="t_c2">--</div><div class="sub" id="s_c2"></div></div></div>
      <div class="meter"><span id="bar_c2"></span></div>
    </div>
    <!-- Shared, because there is one queue and one card. Losing a frame here
         costs it whichever controller it arrived on. -->
    <div class="card"><h2>Data Integrity</h2>
      <div class="state"><span class="dot" id="d_lost"></span>
        <div><div class="big" id="t_lost">--</div><div class="sub" id="s_lost"></div></div></div>
    </div>
    <!-- Is the logger keeping up - with whatever is connected? Built from
         shares of fixed resources (the frame queue, core 1, the card), so it
         reads the same with one sensor or ten and at any frame rate. -->
    <div class="card"><h2>System Health</h2>
      <div class="state"><span class="dot" id="d_drain"></span>
        <div><div class="big" id="t_drain">--</div><div class="sub" id="s_drain"></div></div></div>
      <div class="meter"><span id="drainbar"></span></div>
    </div>
    <!-- Only on a build that brings a CANopen sensor up. Hidden otherwise: a
         card reading "idle" on a plain CAN bus would be a question with no
         answer. This is the card that tells you WHY a sensor is silent, which
         otherwise lives only in the .log on the card. -->
    <div class="card" id="cocard" hidden><h2>Sensor Bring-up</h2>
      <div class="state"><span class="dot" id="d_co"></span>
        <div><div class="big" id="t_co">--</div><div class="sub" id="s_co"></div></div></div>
    </div>
  </div>

  <!-- phones hide each tile's detail line; tapping a tile shows it here -->
  <div class="card" id="hdet" hidden><h2 id="hdet_t"></h2><div class="sub" id="hdet_s"></div></div>

  <!-- then whatever this operator decided matters -->
  <div class="bar" id="viewbar" style="margin-top:16px">
    <button id="customize">Customize dashboard</button>
    <button id="sharelogs" title="The current or latest recording's .log and .meta, zipped">Share logs</button>
    <div class="spacer"></div>
    <span class="sub" id="dashnote">&nbsp;</span>
  </div>
  <!-- Share logs progress: a long log takes minutes, the recording keeps priority -->
  <div class="card" id="shprog" hidden>
    <div class="shrow"><b id="shp_t">Reading logs</b><span class="sub" id="shp_eta"></span>
      <button id="shp_cancel">Cancel</button></div>
    <div class="shbar"><i id="shp_bar"></i></div>
    <div class="sub" id="shp_s">&nbsp;</div>
  </div>

  <div class="bar" id="editbar" hidden style="margin-top:16px">
    <div class="step">
      <span>Columns</span>
      <button id="colminus">&minus;</button><b id="colnum">4</b><button id="colplus">+</button>
    </div>
    <div class="step">
      <span>Rows</span>
      <button id="rowminus">&minus;</button><b id="rownum">2</b><button id="rowplus">+</button>
    </div>
    <button id="fillmap">Fill from frame map</button>
    <button id="fillbus">Fill from bus</button>
    <button id="clearcfg" class="warn">Clear all</button>
    <div class="spacer"></div>
    <button id="donedit" class="pri">Done</button>
  </div>

  <div class="dgrid" id="grid"></div>

  <div class="hint" id="emptyhint" hidden>
    No dashboard has been set up on this logger yet.<br>
    Press <b>Customize dashboard</b>, then tap a cell to choose a signal and how
    to draw it &mdash; or press <b>Fill from frame map</b> to lay out everything
    the loaded <code>.dbc</code> describes, which is how this is normally done at
    a desk before going out.<br>
    <span style="font-size:12.5px">What you build here is written to
    <b>/dash.cfg</b> on the SD card, so it is already there the next time this
    logger starts.</span>
  </div>

  <!-- and the two controls that are needed with cold hands -->
  <div class="grid ctl">
    <div class="card"><h2>Recording</h2>
      <div class="state"><span class="dot" id="d_rec"></span>
        <div><div class="big" id="t_rec">--</div><div class="sub" id="s_rec"></div></div></div>
      <button id="btn" class="start">START</button>
    </div>
    <div class="card"><h2>Logger</h2>
      <div class="state"><span class="dot ok"></span>
        <div><div class="big">RUNNING</div><div class="sub" id="s_up">&nbsp;</div></div></div>
      <button class="reboot" id="rebootbtn">RESTART</button>
    </div>
  </div>
</section>

<!-- ==================== BUS ==================== -->
<section id="v_bus" hidden>
  <!-- One bus at a time rather than two tables side by side. The question a
       reader has here is "what is on THIS wire", and interleaving two buses
       into one table answers a question nobody asked while making the real one
       harder. The selector is remembered for the session. -->
  <div class="bar">
    <div class="step" id="buspick">
      <button class="bussel on" data-bus="1">CAN 1</button
      ><button class="bussel" data-bus="2">CAN 2</button>
    </div>
    <div class="spacer"></div>
    <span class="sub" id="s_buspick">&nbsp;</span>
  </div>

  <div class="card" style="margin-top:12px">
    <h2>Live Signals</h2>
    <div class="scroll">
      <table class="sig"><thead><tr>
        <th class="c1">Message</th><th class="c2">Signal</th>
        <th class="c3 num">Value</th><th class="c4">Unit</th>
      </tr></thead><tbody id="sigs"></tbody></table>
    </div>
    <div class="sub" id="s_sigs">&nbsp;</div>
  </div>

  <div class="card" style="margin-top:12px">
    <h2>Identifiers on the wire</h2>
    <div class="scroll">
      <table><thead><tr>
        <th>ID</th><th>Last payload</th><th>Frames</th><th>Rate</th><th>Mapped</th>
      </tr></thead><tbody id="ids"></tbody></table>
    </div>
    <div class="sub" id="s_ids">&nbsp;</div>
  </div>
</section>

<!-- ==================== SEND ==================== -->
<section id="v_send" hidden>
  <!-- The arm control again, pinned to the top of the screen once the real one
       has scrolled away. With thirty values set up, ARM and DISARM must not be
       a scroll to the top of the page. -->
  <div class="armstick" id="armstick">
    <span class="dot" id="stickdot"></span>
    <b id="stickstate">NOT ARMED</b>
    <span class="sub" id="sticksub"></span>
    <div class="spacer"></div>
    <button id="stickbtn">ARM TRANSMIT</button>
  </div>

  <div class="warnbox">
    <b>This writes to the bus.</b> A frame sent to a live controller can move
    hydraulics, release a brake or enable a drive &mdash; the logger sends what
    it is told and cannot know which. Arm it only when you know what is on the
    other end, and what the value you are about to send does.
  </div>

  <div class="card" id="armcard">
    <h2>Permission</h2>
    <div class="armhead">
      <div class="txt">
        <div class="armstate" id="armstate">NOT ARMED</div>
        <div class="sub" id="armsub">Send is disabled</div>
      </div>
      <button id="armbtn">ARM TRANSMIT</button>
    </div>
    <div class="armbar"><span id="armfill"></span></div>
  </div>

  <!-- Where "Customize dashboard" sits on the other tab: above the thing it
       changes, not buried under it. -->
  <div class="bar" style="margin-top:14px">
    <button id="editsend">Set up sendable values</button>
    <div class="spacer"></div>
    <span class="sub" id="sendcount">&nbsp;</span>
  </div>

  <div class="card" id="savedcard" style="margin-top:12px" hidden>
    <h2>Saved values</h2>
    <div id="sendlist"></div>
    <div class="sub" id="sendnote">&nbsp;</div>
  </div>

  <div class="card" style="margin-top:12px">
    <h2>One-off frame</h2>
    <div class="fields">
      <div><label for="rawid">Identifier</label>
        <input id="rawid" placeholder="0x600" autocomplete="off"></div>
      <div style="grid-column:span 2"><label for="rawdata">Payload, hex</label>
        <input id="rawdata" placeholder="2F10200001000000" autocomplete="off"></div>
    </div>
    <div class="step" id="rawbus" style="margin:8px 0"></div>
    <button id="rawsend" class="pri">Send this frame</button>
    <div class="sub">Up to eight bytes, exactly as typed. This is the way out
      when a value is not in the frame map at all &mdash; nothing about it is
      remembered.</div>
  </div>
</section>

<!-- ==================== LOG ==================== -->
<!-- ==================== SDO ==================== -->
<section id="v_sdo" hidden>
  <div class="card">
    <h2>CANopen object dictionary</h2>
    <div class="sub">Read or write one object on any node, or ask a node what
      it has mapped into its TPDOs. Reading is harmless and allowed at any
      time. <b>Writing changes the device</b> - it is refused while recording,
      and needs the Send tab armed, because some objects are stored in the
      node's own memory and outlive a power cycle.</div>

    <div class="fields" style="margin-top:12px">
      <div><label for="sd_node">Node</label>
           <input id="sd_node" type="number" min="1" max="127" value="1"></div>
      <div><label for="sd_ix">Index</label>
           <input id="sd_ix" value="0x1017"></div>
      <div><label for="sd_sub">Sub</label>
           <input id="sd_sub" value="0"></div>
      <div><label for="sd_len">Bytes</label>
           <select id="sd_len">
             <option value="1">1</option><option value="2" selected>2</option>
             <option value="3">3</option><option value="4">4</option>
           </select></div>
      <div style="grid-column:span 2"><label for="sd_val">Value to write</label>
           <input id="sd_val" value="0"></div>
    </div>
    <div class="sub">Index, sub and value may be hex (0x1017) or decimal.</div>

    <div class="bar" style="margin-top:12px">
      <button id="sd_read" class="pri">Read</button>
      <button id="sd_map">Read TPDO mapping</button>
      <div class="spacer"></div>
      <button id="sd_write" class="warn">Write to node</button>
    </div>

    <div id="sd_out" class="sub" style="margin-top:12px">Nothing read yet.</div>
    <div id="sd_dbc" hidden>
      <h4>Frame-map lines for what this node sends</h4>
      <div class="sub">Generated from the mapping the node reported. Paste into
        your <code>.dbc</code> and give the signals names that mean something -
        these are only the shape.</div>
      <textarea id="sd_dbctext" rows="10" readonly
                style="width:100%;margin-top:8px;font-family:monospace"></textarea>
    </div>
  </div>
</section>

<section id="v_log" hidden>
  <div class="card"><h2>Live Log</h2><div id="term"></div></div>
</section>

<div class="foot" id="foot">&nbsp;</div>
<div id="toasts"></div>

<!-- the dashboard cell editor -->
<div class="sheet" id="sheet">
  <div class="sheetbox">
    <h3 id="sheettitle">Cell</h3>
    <div class="preview"><div class="cell" id="prevcell"></div></div>

    <h4>Signal</h4>
    <div class="step" id="ebus" style="margin-bottom:8px"></div>
    <input id="sfilter" placeholder="Search messages and signals" autocomplete="off">
    <div class="slist" id="slist" style="margin-top:8px"></div>

    <h4>How to draw it</h4>
    <div class="wpick" id="wpick"></div>

    <h4>Details</h4>
    <div class="fields">
      <div><label for="f_label">Title</label><input id="f_label" autocomplete="off"></div>
      <div id="fw_unit"><label for="f_unit">Unit</label><input id="f_unit" autocomplete="off"></div>
      <div id="fw_dec"><label for="f_dec">Decimals</label><input id="f_dec" type="number" min="0" max="6"></div>
      <div id="fw_lo"><label for="f_lo">Minimum</label><input id="f_lo" type="number" step="any"></div>
      <div id="fw_hi"><label for="f_hi">Maximum</label><input id="f_hi" type="number" step="any"></div>
    </div>
    <div class="hint" id="statenote" hidden style="margin-top:10px"></div>

    <h4 id="h_thresh">Colour thresholds &mdash; optional</h4>
    <div class="fields" id="fw_thresh">
      <div><label for="f_warn">Amber past</label><input id="f_warn" type="number" step="any" placeholder="none"></div>
      <div><label for="f_crit">Red past</label><input id="f_crit" type="number" step="any" placeholder="none"></div>
    </div>
    <div class="chk" id="fw_lowbad">
      <input type="checkbox" id="f_lowbad"><label for="f_lowbad">Low values are the bad ones (a level or a pressure that must not drop)</label>
    </div>

    <div class="acts">
      <button id="e_del" class="warn">Remove</button>
      <button id="e_cancel">Cancel</button>
      <button id="e_ok" class="pri">Apply</button>
    </div>
  </div>
</div>

<!-- setting up the values that can be sent -->
<div class="sheet" id="txsheet">
  <div class="sheetbox">
    <h3>Values that can be sent</h3>
    <div class="sub" style="margin-bottom:14px">Set these up here, before you go
      out. Choose the signal from the frame map, then decide how the value is
      picked &mdash; a list of the four tyre sizes your fleet actually uses is a
      far better thing to hand somebody standing next to a running machine than
      an empty number box.</div>
    <div class="card" style="margin-bottom:14px">
      <h2>Which bus</h2>
      <div class="sub" style="margin:0 0 8px">Values already set up for the
        other bus stay exactly as they are. This chooses which frame map the
        list below offers, and which controller a value added from here will
        be sent on.</div>
      <div class="step" id="txbus"></div>
    </div>

    <div class="card" style="margin-bottom:14px">
      <h2>Fill from the frame map</h2>
      <div class="sub" style="margin:0 0 4px">Most machines take their settings
        from one message. Choose it, and every signal in it becomes a value you
        can send, with the input guessed from the file &mdash; a signal the
        <code>.dbc</code> gives names to becomes a list, a one-bit signal becomes
        two states, a signal with a declared range becomes a slider, anything
        else a number box. Change any of them below.</div>
      <select id="txfillmsg"></select>
      <button id="txfill">Add every signal in this message</button>
    </div>

    <div id="txeditlist"></div>
    <div class="acts">
      <button id="tx_add">Add a value</button>
      <button id="tx_cancel">Cancel</button>
      <button id="tx_ok" class="pri">Apply</button>
    </div>
  </div>
</div>

<!-- the setup file: one sheet, reachable from every tab -->
<div class="sheet" id="cfgsheet">
  <div class="sheetbox">
    <h3>Setup file</h3>
    <div class="sub" style="margin-bottom:14px">Everything you customize on this
      logger lives in one file, <b>/dash.cfg</b> on the SD card &mdash; the
      dashboard cells <i>and</i> the values that can be sent. There is nothing
      else to back up, and nothing else to copy onto the next machine.</div>

    <div class="card"><h2>What is on this logger now</h2>
      <div class="big" id="cfgsummary">&mdash;</div>
      <div class="sub" id="cfgbytes">&nbsp;</div>
    </div>

    <h4>Export</h4>
    <div class="sub">Downloads <b>logger.bundle</b> to the phone or laptop you
      are holding &mdash; the frame maps and this layout together, because a
      layout without the maps it was built against is a page full of
      &ldquo;unknown&rdquo;. Copy that one file onto another logger&rsquo;s card
      and it unpacks itself at boot. Nothing here changes and no card is
      written, so it is safe to press at any time &mdash; including in the
      middle of a recording.</div>
    <button class="cfgexport pri">Export to this device</button>

    <h4>Import</h4>
    <div class="sub">Replaces <b>both</b> halves &mdash; the dashboard and the
      sendable values &mdash; on the SD card and in the logger&rsquo;s own
      memory. Export first if you want the current one back.</div>
    <button class="cfgimport">Import from this device</button>

    <div class="acts">
      <button id="cfg_close" class="pri">Close</button>
    </div>
  </div>
</div>

<!-- which node of the frame map this logger is, asked FIRST because it is
     what both Fill buttons need in order to be useful -->
<div class="sheet" id="rolesheet">
  <div class="sheetbox">
    <h3>Which of these is this logger?</h3>
    <div class="sub" style="margin-bottom:14px">A <code>.dbc</code> says who
      <b>sends</b> each message, but not which of those nodes is the box you are
      holding &mdash; and that is the whole difference between a reading and a
      command. Answer it and <b>Fill</b> puts what your node sends on the
      <b>Send</b> tab and everything else on the <b>dashboard</b>.
      <br><br>Recording never changes: every frame that arrives is logged
      whoever the file says sends it.</div>

    <div id="rolelist"></div>
    <div class="sub" id="rolenote">&nbsp;</div>

    <div class="acts">
      <button id="role_close" class="pri">Done</button>
    </div>
  </div>
</div>

<!-- will this dashboard still answer while the logger records? -->
<div class="sheet" id="websheet">
  <div class="sheetbox">
    <h3>Will this dashboard still answer while it records?</h3>
    <div class="sub" style="margin-bottom:14px">The frame maps and this web
      server come out of the same memory. A big map does not stop the logger
      <b>recording</b> &mdash; every frame is captured whole whatever happens
      here &mdash; but it can leave the board unable to accept a connection, and
      then this page stops loading a minute into the run and does not come back.
      <br><br>There are two answers and no middle one. In the band between them
      the same map served 46%, 3%, 95%, 3% and 99.9% on five consecutive runs,
      so &ldquo;probably&rdquo; would describe the run rather than the choice
      &mdash; and it is the choice being made here.</div>

    <div class="card" style="margin-bottom:14px">
      <div class="state"><span class="dot" id="webdot"></span>
        <div><div class="big" id="webhead">&mdash;</div>
             <div class="sub" id="webwhy">&nbsp;</div></div></div>
    </div>

    <div class="card" style="margin-bottom:14px" id="webnmcard">
      <h2>Longest signal name kept</h2>
      <div class="sub" style="margin:0 0 8px">The single biggest lever on the
        memory a map costs. Shorter names are <b>abbreviated</b>, not clipped
        &mdash; <code>CoolantTemperature</code> becomes <code>ClntTmprtr</code>
        &mdash; and the layout references are rewritten to match, so nothing
        stops resolving.</div>
      <div class="step" id="webnm"></div>
    </div>

    <div id="webfix"></div>

    <div class="acts">
      <button id="web_trim">Trim the map to fit</button>
      <button id="web_close" class="pri">Done</button>
    </div>
  </div>
</div>

<input type="file" id="filepick" accept=".cfg,.txt,text/plain" hidden>
<input type="file" id="dbcpick" accept=".dbc,text/plain" hidden>
)HTML";

/* ==========================================================================
 *  PART 3 - the widget engine, the layout format, and polling.
 *
 *  The widgets are hand-drawn SVG because the page has to work from a hotspot
 *  with no route to the internet, which rules out every gauge library there is.
 *  They are built ONCE, when a cell is created, and afterwards an update only
 *  moves a needle and rewrites one string - no innerHTML, no re-layout, which
 *  is what makes five updates a second cost nothing on the browser side.
 *
 *  On the logger's side the cost is one request carrying only the cells that
 *  exist, and only for the tab that is actually on screen. A backgrounded
 *  browser tab polls nothing at all.
 * ======================================================================== */
static const char PAGE_3[] PROGMEM = R"HTML(<script>
"use strict";
var NS = 'http://www.w3.org/2000/svg';
function q(id){ return document.getElementById(id); }
function el(tag, cls, txt){
  var e = document.createElement(tag);
  if(cls) e.className = cls;
  if(txt !== undefined) e.textContent = txt;
  return e;
}
function sv(tag, attrs){
  var e = document.createElementNS(NS, tag), k;
  for(k in attrs) e.setAttribute(k, attrs[k]);
  return e;
}
function esc(s){
  return String(s).replace(/[&<>]/g, function(c){
    return c === '&' ? '&amp;' : (c === '<' ? '&lt;' : '&gt;');
  });
}
function hms(s){
  var h = Math.floor(s/3600), m = Math.floor(s/60)%60, x = s%60;
  return (h<10?'0':'')+h+':'+(m<10?'0':'')+m+':'+(x<10?'0':'')+x;
}

/* ---------------------------------------------------------------------------
 *  The layout, in the same text format the card holds.
 *
 *  Parsed and written here as well as on the logger, deliberately: it means
 *  Export is literally what the device stores, Import is the same bytes going
 *  back, and there is no second representation that could disagree with the
 *  first. The device re-serialises whatever it receives, so its writer stays
 *  the one that decides the canonical form.
 * -------------------------------------------------------------------------*/
var CFG = { cols:4, rows:2, poll:200, role:'', cells:{}, tx:{} };
/* How many cells this firmware can store. Told to us by /api/dash rather than
   written down here, so the two cannot drift apart. */
var MAXCELLS = 48, MAXSEND = 32;
/* How many controllers this firmware has. Kept in one place so the page has a
   single answer, and so a third bus would be a number rather than a rewrite. */
var NBUS  = 2;

/* One frame map per bus, fetched on demand and cached. DBC is whichever of
   them the OPEN EDITOR is about - every dialog edits one cell or one setpoint,
   and that belongs to exactly one bus, so the twenty places that read DBC.m
   stay as they are and only the swap has to be got right. */
var DBCS  = [null, null];
var DBC   = { loaded:0, m:[] };
var EDBUS = 1;                    /* the bus the open editor is working on */
var BUS   = 1;                    /* the bus the Bus tab is showing        */

function edBus(){ return EDBUS; }
var GEN = 0;

function cellsCount(){ return Math.min(CFG.cols * CFG.rows, MAXCELLS); }

/* Slots are one flat list drawn left to right, top to bottom, so taking a cell
   out of the middle leaves a hole in that list. Close it by pulling everything
   after it back one place - which is what "shift the ones in front up" means
   on a grid. Gaps BEFORE the removed slot are left alone: those are ones
   somebody made on purpose by dragging, and closing them would rearrange a
   layout the operator had already settled. */
function removeCell(slot){
  delete CFG.cells[slot];
  Object.keys(CFG.cells).map(Number).sort(function(a, b){ return a - b; })
    .forEach(function(k){
      if(k > slot){ CFG.cells[k - 1] = CFG.cells[k]; delete CFG.cells[k]; }
    });
}

/* Splits a line into key=value pairs, honouring quotes so a title can contain
 * spaces. Mirrors nextPair() in dash.cpp. */
function pairs(rest){
  var out = {}, i = 0, n = rest.length;
  while(i < n){
    while(i < n && /\s/.test(rest[i])) i++;
    if(i >= n) break;
    var k = '';
    while(i < n && rest[i] !== '=' && !/\s/.test(rest[i])) k += rest[i++];
    var v = '';
    if(rest[i] === '='){
      i++;
      if(rest[i] === '"'){
        i++;
        while(i < n && rest[i] !== '"') v += rest[i++];
        if(rest[i] === '"') i++;
      } else {
        while(i < n && !/\s/.test(rest[i])) v += rest[i++];
      }
    }
    if(k) out[k] = v;
  }
  return out;
}
function numOr(v, dflt){
  if(v === undefined || v === '') return dflt;
  var f = parseFloat(v);
  return isFinite(f) ? f : dflt;
}

/* Which bus a cell or setpoint belongs to, as the file writes it: one-based,
   and absent means bus 1. Kept one-based on the client too, because every
   label the operator sees says CAN 1 and CAN 2 and a page that counted from
   zero internally would eventually show it. */
function busOr(v){
  var n = parseInt(v, 10);
  return (n >= 1 && n <= NBUS) ? n : 1;
}

function parseCfg(text){
  var c = { cols:4, rows:2, poll:200, role:'', cells:{}, tx:{} };
  text.split(/\r?\n/).forEach(function(line){
    line = line.replace(/^\s+/, '');
    if(!line || line[0] === '#') return;
    var sp = line.indexOf(' ');
    if(sp < 0) return;
    var kw = line.slice(0, sp), rest = line.slice(sp + 1);

    if(kw === 'grid'){
      var g = rest.trim().split(/\s+/);
      c.cols = Math.max(1, Math.min(6, parseInt(g[0], 10) || 4));
      c.rows = Math.max(1, Math.min(8, parseInt(g[1], 10) || 2));
    } else if(kw === 'poll'){
      c.poll = Math.max(100, Math.min(5000, parseInt(rest, 10) || 200));
    } else if(kw === 'role' || kw === 'node'){
      /* 'node' is what this was called in an earlier version. Reading both
         means a setup file from any of them keeps its answer. */
      c.role = rest.trim().replace(/^"|"$/g, '');
    } else if(kw === 'cell' || kw === 'send'){
      var sp2 = rest.indexOf(' ');
      if(sp2 < 0) return;
      var idx = parseInt(rest.slice(0, sp2), 10);
      var p = pairs(rest.slice(sp2 + 1));
      if(!isFinite(idx)) return;

      if(kw === 'cell'){
        if(!p.sig) return;
        c.cells[idx] = {
          w: p.widget || 'number', sig: p.sig, b: busOr(p.bus),
          label: p.label || '', unit: p.unit || '',
          lo: numOr(p.lo, 0), hi: numOr(p.hi, 100),
          dec: p.dec === undefined ? null : parseInt(p.dec, 10),
          warn: p.warn === undefined ? null : numOr(p.warn, null),
          crit: p.crit === undefined ? null : numOr(p.crit, null),
          lowbad: p.lowbad === '1' ? 1 : 0
        };
      } else {
        if(!p.label) return;
        c.tx[idx] = {
          label: p.label, sig: p.sig || '', b: busOr(p.bus), unit: p.unit || '',
          lo: numOr(p.lo, 0), hi: numOr(p.hi, 0),
          step: numOr(p.step, 1), preset: numOr(p.preset, 0),
          dec: p.dec === undefined ? null : parseInt(p.dec, 10),
          style: p.style || 'number', choices: p.choices || '',
          id: p.id || '', data: p.data || '', ext: p.ext === '1' ? 1 : 0,
          cyclic: numOr(p.cyclic, 0),
          /* The manual override: which signal of this message selects the
             payload, and which code this value travels under. Both or
             neither - a selector with no code cannot build a frame. */
          msel: p.msel || '',
          mxc: p.mxc === undefined ? null : (parseInt(p.mxc, 10) || 0),
          raw: p.id !== undefined || p.data !== undefined
        };
        /* 'mux=1' is what an earlier version wrote to mark a value as one
           payload of a multiplexed message. The message name and the frame map
           say that now, so it is read and not written back. */
      }
    }
  });
  return c;
}

function quote(v){
  v = String(v === undefined || v === null ? '' : v).replace(/["\n]/g, '');
  return (v === '' || /\s/.test(v)) ? '"' + v + '"' : v;
}
function trimNum(v){
  var s = (Math.round(v * 1000) / 1000).toFixed(3);
  return s.replace(/\.?0+$/, '') || '0';
}

function dumpCfg(){
  var out = ['version 1', 'grid ' + CFG.cols + ' ' + CFG.rows, 'poll ' + CFG.poll];
  if(CFG.role) out.push('role ' + quote(CFG.role));
  Object.keys(CFG.cells).map(Number).sort(function(a,b){return a-b;}).forEach(function(i){
    var c = CFG.cells[i];
    if(!c || !c.sig) return;
    var s = 'cell ' + i + ' widget=' + c.w + ' sig=' + quote(c.sig);
    /* Only when it is not bus 1, so a single-bus layout round trips to exactly
       the file it came from - the firmware writes it the same way. */
    if(c.b > 1) s += ' bus=' + c.b;
    if(c.label) s += ' label=' + quote(c.label);
    if(c.unit)  s += ' unit=' + quote(c.unit);
    s += ' lo=' + trimNum(c.lo) + ' hi=' + trimNum(c.hi);
    if(c.dec !== null && c.dec !== undefined && isFinite(c.dec)) s += ' dec=' + c.dec;
    if(c.warn !== null && c.warn !== undefined) s += ' warn=' + trimNum(c.warn);
    if(c.crit !== null && c.crit !== undefined) s += ' crit=' + trimNum(c.crit);
    if(c.lowbad) s += ' lowbad=1';
    out.push(s);
  });
  Object.keys(CFG.tx).map(Number).sort(function(a,b){return a-b;}).forEach(function(i){
    var t = CFG.tx[i];
    if(!t || !t.label) return;
    var s = 'send ' + i + ' label=' + quote(t.label);
    if(t.b > 1) s += ' bus=' + t.b;
    if(t.raw){
      s += ' id=' + (t.id || '0x000');
      if(t.ext) s += ' ext=1';
      s += ' data=' + (t.data || '');
    } else {
      if(!t.sig) return;
      s += ' sig=' + quote(t.sig);
      if(t.unit) s += ' unit=' + quote(t.unit);
      s += ' lo=' + trimNum(t.lo) + ' hi=' + trimNum(t.hi) +
           ' step=' + trimNum(t.step) + ' preset=' + trimNum(t.preset);
      if(t.dec !== null && t.dec !== undefined && isFinite(t.dec)) s += ' dec=' + t.dec;
      s += ' style=' + (t.style || 'number');
      if(t.choices) s += ' choices=' + quote(t.choices);
    }
    if(t.msel){
      s += ' msel=' + quote(t.msel) + ' mxc='
         + ((t.mxc === null || t.mxc === undefined) ? 0 : Math.round(t.mxc));
    }
    if(t.cyclic) s += ' cyclic=' + Math.round(t.cyclic);
    out.push(s);
  });
  return out.join('\n') + '\n';
}

/* ---------------------------------------------------------------------------
 *  Drawing
 * -------------------------------------------------------------------------*/
function clamp01(x){ return x < 0 ? 0 : (x > 1 ? 1 : x); }
function frac(c, v){
  var span = c.hi - c.lo;
  return span > 0 ? clamp01((v - c.lo) / span) : 0;
}
function decOf(c){
  if(c.dec !== null && c.dec !== undefined && isFinite(c.dec)) return c.dec;
  var span = Math.abs(c.hi - c.lo);
  return span >= 200 ? 0 : (span >= 20 ? 1 : 2);
}
function fmtVal(v, d){
  if(!isFinite(v)) return '--';
  return v.toFixed(d);
}
/* Tick labels have to fit in nine pixels of a dial, so they lose the decimals
   the readout keeps. */
function tickLabel(v){
  var a = Math.abs(v);
  if(a >= 1000) return (v / 1000).toFixed(a >= 10000 ? 0 : 1) + 'k';
  if(a >= 10 || v === 0) return v.toFixed(0);
  if(a >= 1) return v.toFixed(1);
  return v.toFixed(2);
}

/* Where the coloured bands sit, in value space. With lowbad set the dangerous
   end is the bottom - a hydraulic level or a pressure that must not drop - and
   the bands run the other way. */
function zoneSpans(c){
  var out = [];
  if(c.lowbad){
    if(c.warn !== null && c.warn !== undefined) out.push({a:c.lo, b:c.warn, k:'warn'});
    if(c.crit !== null && c.crit !== undefined) out.push({a:c.lo, b:c.crit, k:'bad'});
  } else {
    if(c.warn !== null && c.warn !== undefined) out.push({a:c.warn, b:c.hi, k:'warn'});
    if(c.crit !== null && c.crit !== undefined) out.push({a:c.crit, b:c.hi, k:'bad'});
  }
  return out;
}
function zoneOf(c, v){
  if(!isFinite(v)) return 'ok';
  var w = c.warn, r = c.crit;
  if(c.lowbad){
    if(r !== null && r !== undefined && v <= r) return 'bad';
    if(w !== null && w !== undefined && v <= w) return 'warn';
  } else {
    if(r !== null && r !== undefined && v >= r) return 'bad';
    if(w !== null && w !== undefined && v >= w) return 'warn';
  }
  return 'ok';
}
function zoneColour(k){
  return k === 'bad' ? 'var(--bad)' : (k === 'warn' ? 'var(--warn)' : 'var(--acc)');
}

function pol(cx, cy, r, deg){
  var a = (deg - 90) * Math.PI / 180;
  return [cx + r * Math.cos(a), cy + r * Math.sin(a)];
}
function arcp(cx, cy, r, a0, a1){
  var p = pol(cx, cy, r, a0), s = pol(cx, cy, r, a1);
  return 'M' + p[0].toFixed(2) + ' ' + p[1].toFixed(2) +
         'A' + r + ' ' + r + ' 0 ' + (Math.abs(a1 - a0) > 180 ? 1 : 0) + ' ' +
         (a1 > a0 ? 1 : 0) + ' ' + s[0].toFixed(2) + ' ' + s[1].toFixed(2);
}
function spin(node, cx, cy){
  node.setAttribute('style', 'transform-box:view-box;transform-origin:' +
    cx + 'px ' + cy + 'px;transition:transform var(--tt) linear');
}

/* A dial: the shape behind the speedometer, the half-gauge and the centre-zero
   angle indicator. They differ only in how far they sweep and where the value
   arc starts from. */
function dial(c, o){
  var g = sv('svg', {viewBox:o.vb, preserveAspectRatio:'xMidYMid meet'});
  var a0 = o.a0, a1 = o.a1, span = a1 - a0;
  function ang(v){ return a0 + span * frac(c, v); }

  g.appendChild(sv('path', {d:arcp(o.cx,o.cy,o.r,a0,a1), fill:'none',
    stroke:'var(--track)', 'stroke-width':9, 'stroke-linecap':'round'}));

  zoneSpans(c).forEach(function(z){
    var s = ang(z.a), e = ang(z.b);
    if(Math.abs(e - s) < 0.5) return;
    g.appendChild(sv('path', {d:arcp(o.cx,o.cy,o.r,Math.min(s,e),Math.max(s,e)),
      fill:'none', stroke:z.k === 'bad' ? 'var(--bad)' : 'var(--warn)',
      'stroke-width':9, opacity:0.8}));
  });

  /* The reading, as an arc. On a centre-zero dial it grows out of the middle
     in whichever direction the value went, which is what makes a steering
     angle readable at a glance instead of requiring the number to be read. */
  var base = o.centre ? a0 + span / 2 : a0;
  var lead = sv('path', {fill:'none', stroke:'var(--acc)', 'stroke-width':9,
    'stroke-linecap':'round', d:''});
  g.appendChild(lead);

  var n = o.ticks || 5;
  for(var i = 0; i <= n; i++){
    var t = a0 + span * i / n;
    var p1 = pol(o.cx, o.cy, o.r - 7, t), p2 = pol(o.cx, o.cy, o.r - 16, t);
    g.appendChild(sv('line', {x1:p1[0].toFixed(1), y1:p1[1].toFixed(1),
      x2:p2[0].toFixed(1), y2:p2[1].toFixed(1),
      stroke:(o.centre && i * 2 === n) ? 'var(--txt)' : 'var(--dim)',
      'stroke-width':(o.centre && i * 2 === n) ? 2.4 : 1.6}));

    var lp = pol(o.cx, o.cy, o.r + 13, t);
    var tl = sv('text', {x:lp[0].toFixed(1), y:(lp[1] + 3.2).toFixed(1),
      fill:'var(--dim)', 'font-size':9, 'text-anchor':'middle'});
    tl.textContent = tickLabel(c.lo + (c.hi - c.lo) * i / n);
    g.appendChild(tl);

    if(i < n){
      for(var m = 1; m < 4; m++){
        var mt = t + (span / n) * (m / 4);
        var q1 = pol(o.cx, o.cy, o.r - 7, mt), q2 = pol(o.cx, o.cy, o.r - 11, mt);
        g.appendChild(sv('line', {x1:q1[0].toFixed(1), y1:q1[1].toFixed(1),
          x2:q2[0].toFixed(1), y2:q2[1].toFixed(1),
          stroke:'var(--line)', 'stroke-width':1.2}));
      }
    }
  }

  var needle = sv('g', {});
  needle.appendChild(sv('path', {fill:'var(--txt)',
    d:'M' + (o.cx - 3.4) + ' ' + o.cy + 'L' + o.cx + ' ' + (o.cy - (o.r - 13)) +
      'L' + (o.cx + 3.4) + ' ' + o.cy + 'Z'}));
  needle.appendChild(sv('circle', {cx:o.cx, cy:o.cy, r:5, fill:'var(--txt)'}));
  needle.appendChild(sv('circle', {cx:o.cx, cy:o.cy, r:2.2, fill:'var(--panel)'}));
  spin(needle, o.cx, o.cy);
  g.appendChild(needle);

  return {node:g, set:function(v, txt, z){
    var a = isFinite(v) ? ang(v) : a0;
    needle.style.transform = 'rotate(' + a.toFixed(2) + 'deg)';
    lead.setAttribute('stroke', zoneColour(z));
    if(!isFinite(v) || Math.abs(a - base) < 0.5){ lead.setAttribute('d', ''); }
    else { lead.setAttribute('d',
      arcp(o.cx, o.cy, o.r, Math.min(base, a), Math.max(base, a))); }
  }};
}

function compass(c){
  var cx = 74, cy = 74, r = 48;
  var g = sv('svg', {viewBox:'0 0 148 148', preserveAspectRatio:'xMidYMid meet'});
  g.appendChild(sv('circle', {cx:cx, cy:cy, r:r, fill:'none',
    stroke:'var(--track)', 'stroke-width':9}));

  var marks = ['0', '45', '90', '135', '180', '225', '270', '315'];
  for(var i = 0; i < 8; i++){
    var a = i * 45;
    var p1 = pol(cx, cy, r - 6, a), p2 = pol(cx, cy, r - (i % 2 ? 11 : 15), a);
    g.appendChild(sv('line', {x1:p1[0].toFixed(1), y1:p1[1].toFixed(1),
      x2:p2[0].toFixed(1), y2:p2[1].toFixed(1),
      stroke:i % 2 ? 'var(--line)' : 'var(--dim)', 'stroke-width':i % 2 ? 1.2 : 1.8}));
    if(i % 2 === 0){
      var lp = pol(cx, cy, r + 13, a);
      var t = sv('text', {x:lp[0].toFixed(1), y:(lp[1] + 3.2).toFixed(1),
        fill:'var(--dim)', 'font-size':9, 'text-anchor':'middle'});
      t.textContent = marks[i];
      g.appendChild(t);
    }
  }

  var needle = sv('g', {});
  needle.appendChild(sv('path', {fill:'var(--acc)',
    d:'M' + cx + ' ' + (cy - (r - 14)) + 'L' + (cx - 6) + ' ' + cy +
      'L' + (cx + 6) + ' ' + cy + 'Z'}));
  needle.appendChild(sv('path', {fill:'var(--dim)',
    d:'M' + cx + ' ' + (cy + (r - 22)) + 'L' + (cx - 5) + ' ' + cy +
      'L' + (cx + 5) + ' ' + cy + 'Z'}));
  needle.appendChild(sv('circle', {cx:cx, cy:cy, r:4.4, fill:'var(--txt)'}));
  spin(needle, cx, cy);
  g.appendChild(needle);

  return {node:g, set:function(v, txt, z){
    /* A compass reads all the way round, so the configured range maps onto a
       full turn rather than onto a sweep with a dead sector at the bottom. */
    var deg = isFinite(v) ? frac(c, v) * 360 : 0;
    needle.style.transform = 'rotate(' + deg.toFixed(2) + 'deg)';
    needle.firstChild.setAttribute('fill', zoneColour(z));
  }};
}

/* One builder for the horizontal bar and the vertical tank: same track, same
   fill, same bands, rotated. */
function bar(c, vert){
  var g, track, fill, L = 168;
  if(vert){
    g = sv('svg', {viewBox:'0 0 84 126', preserveAspectRatio:'xMidYMid meet'});
    L = 108;
    track = sv('rect', {x:26, y:8, width:32, height:L, rx:11, fill:'var(--track)'});
    fill  = sv('rect', {x:26, y:8 + L, width:32, height:0, rx:11, fill:'var(--acc)'});
  } else {
    g = sv('svg', {viewBox:'0 0 200 48', preserveAspectRatio:'xMidYMid meet'});
    track = sv('rect', {x:8, y:12, width:L + 16, height:17, rx:8.5, fill:'var(--track)'});
    fill  = sv('rect', {x:8, y:12, width:0, height:17, rx:8.5, fill:'var(--acc)'});
  }
  g.appendChild(track);

  zoneSpans(c).forEach(function(z){
    var f0 = frac(c, Math.min(z.a, z.b)), f1 = frac(c, Math.max(z.a, z.b));
    if(f1 - f0 < 0.01) return;
    var col = z.k === 'bad' ? 'var(--bad)' : 'var(--warn)';
    if(vert){
      g.appendChild(sv('rect', {x:26, y:(8 + L - f1 * L).toFixed(1), width:32,
        height:((f1 - f0) * L).toFixed(1), fill:col, opacity:0.22}));
    } else {
      g.appendChild(sv('rect', {x:(8 + 8 + f0 * L).toFixed(1), y:12,
        width:((f1 - f0) * L).toFixed(1), height:17, fill:col, opacity:0.22}));
    }
  });
  g.appendChild(fill);
  fill.setAttribute('style', 'transition:width var(--tt) linear,' +
                             'height var(--tt) linear,y var(--tt) linear');

  var lo = sv('text', {fill:'var(--dim)', 'font-size':9});
  var hi = sv('text', {fill:'var(--dim)', 'font-size':9});
  if(vert){
    lo.setAttribute('x', 64); lo.setAttribute('y', 8 + L);
    hi.setAttribute('x', 64); hi.setAttribute('y', 14);
  } else {
    lo.setAttribute('x', 8);   lo.setAttribute('y', 43);
    hi.setAttribute('x', 192); hi.setAttribute('y', 43);
    hi.setAttribute('text-anchor', 'end');
  }
  lo.textContent = tickLabel(c.lo);
  hi.textContent = tickLabel(c.hi);
  g.appendChild(lo); g.appendChild(hi);

  return {node:g, set:function(v, txt, z){
    var f = isFinite(v) ? frac(c, v) : 0;
    if(vert){
      fill.setAttribute('height', (f * L).toFixed(1));
      fill.setAttribute('y', (8 + L - f * L).toFixed(1));
    } else {
      fill.setAttribute('width', (f * (L + 16)).toFixed(1));
    }
    fill.setAttribute('fill', zoneColour(z));
  }};
}

function thermo(c){
  var g = sv('svg', {viewBox:'0 0 124 132', preserveAspectRatio:'xMidYMid meet'});
  var top = 10, H = 74, x = 44, w = 22, bx = x + w / 2, by = top + H + 24, br = 19;

  g.appendChild(sv('rect', {x:x, y:top, width:w, height:H + 16, rx:w / 2,
    fill:'var(--track)'}));
  g.appendChild(sv('circle', {cx:bx, cy:by, r:br, fill:'var(--track)'}));

  /* Beside the tube, not over it: a band painted across the glass reads as
     something inside the thermometer rather than as a mark on the scale. */
  zoneSpans(c).forEach(function(z){
    var f0 = frac(c, Math.min(z.a, z.b)), f1 = frac(c, Math.max(z.a, z.b));
    if(f1 - f0 < 0.01) return;
    g.appendChild(sv('rect', {x:x + w + 3, y:(top + H - f1 * H).toFixed(1),
      width:5, height:((f1 - f0) * H).toFixed(1), rx:2.5,
      fill:z.k === 'bad' ? 'var(--bad)' : 'var(--warn)', opacity:0.75}));
  });

  var col  = sv('rect', {x:x + 5, y:top + H, width:w - 10, height:0,
    fill:'var(--acc)'});
  var bulb = sv('circle', {cx:bx, cy:by, r:br - 5, fill:'var(--acc)'});
  col.setAttribute('style', 'transition:height var(--tt) linear,y var(--tt) linear');
  g.appendChild(col);
  g.appendChild(bulb);

  for(var i = 0; i <= 4; i++){
    var y = top + H - (H * i / 4);
    g.appendChild(sv('line', {x1:x - 9, y1:y, x2:x - 3, y2:y,
      stroke:'var(--line)', 'stroke-width':1.5}));
    var t = sv('text', {x:x - 12, y:y + 3.2, fill:'var(--dim)', 'font-size':9,
      'text-anchor':'end'});
    t.textContent = tickLabel(c.lo + (c.hi - c.lo) * i / 4);
    g.appendChild(t);
  }

  return {node:g, set:function(v, txt, z){
    var f = isFinite(v) ? frac(c, v) : 0;
    col.setAttribute('height', (f * H).toFixed(1));
    col.setAttribute('y', (top + H - f * H).toFixed(1));
    col.setAttribute('fill', zoneColour(z));
    bulb.setAttribute('fill', zoneColour(z));
  }};
}

/* A number and where it has been. The history lives in the browser: the logger
   sends one value per poll and never has to remember anything. */
function spark(c){
  var W = 196, H = 54, N = 90;
  var g = sv('svg', {viewBox:'0 0 200 60', preserveAspectRatio:'none'});
  var line = sv('polyline', {fill:'none', stroke:'var(--acc)', 'stroke-width':2,
    'stroke-linejoin':'round', 'stroke-linecap':'round', points:''});
  var area = sv('polygon', {fill:'var(--acc)', opacity:0.13, points:''});
  g.appendChild(sv('line', {x1:2, y1:H/2 + 3, x2:W, y2:H/2 + 3,
    stroke:'var(--line)', 'stroke-width':1, 'stroke-dasharray':'3 4'}));
  g.appendChild(area); g.appendChild(line);
  var dot = sv('circle', {cx:-9, cy:0, r:3, fill:'var(--acc)'});
  g.appendChild(dot);

  var hist = [];
  return {node:g, set:function(v, txt, z){
    if(isFinite(v)) hist.push(v);
    while(hist.length > N) hist.shift();
    if(hist.length < 2){ line.setAttribute('points', ''); return; }

    /* Newest at the right, growing leftwards, so the trace is anchored where
       the eye looks for "now" and a half-full history is a short line at the
       right rather than a stub in the corner. */
    var pts = '', i, x, y, first = W;
    for(i = 0; i < hist.length; i++){
      x = W - (hist.length - 1 - i) * ((W - 4) / (N - 1));
      y = 3 + (H - 6) * (1 - frac(c, hist[i]));
      if(i === 0) first = x;
      pts += x.toFixed(1) + ',' + y.toFixed(1) + ' ';
    }
    line.setAttribute('points', pts);
    area.setAttribute('points', first.toFixed(1) + ',' + (H + 3) + ' ' + pts +
                                x.toFixed(1) + ',' + (H + 3));
    line.setAttribute('stroke', zoneColour(z));
    area.setAttribute('fill', zoneColour(z));
    dot.setAttribute('cx', x.toFixed(1));
    dot.setAttribute('cy', y.toFixed(1));
    dot.setAttribute('fill', zoneColour(z));
  }};
}

/* A named state rather than a number: a gear, a mode, a fault line. The colour
   is guessed from the word, because the DBC says what a value is called and
   never says whether it is good news. */
var GOOD = /^(off|ok|normal|none|ready|idle|forward|closed|inactive|no|0|false)$/i;
var BUSY = /^(on|run|running|active|open|enabled|yes|1|true|auto|drive)$/i;
var BAD  = /(fault|error|fail|alarm|emerg|overheat|overload|critical|stop|trip|bad)/i;
var WARNW = /(warn|caution|degrad|limit|reduced|service)/i;
function pill(c){
  var p = el('div', 'pill', '--');
  return {node:p, set:function(v, txt, z){
    var s = (txt === null || txt === undefined || txt === '') ? '--' : String(txt);
    p.textContent = s;
    var k = 'p-acc';
    if(z === 'bad' || BAD.test(s)) k = 'p-bad';
    else if(z === 'warn' || WARNW.test(s)) k = 'p-warn';
    else if(GOOD.test(s)) k = 'p-ok';
    else if(BUSY.test(s)) k = 'p-acc';
    p.className = 'pill ' + k;
  }};
}

var WIDGETS = [
  {id:'gauge',   name:'Gauge',   hint:'speed, rpm, flow'},
  {id:'arc',     name:'Half',    hint:'pressure, load'},
  {id:'angle',   name:'Angle',   hint:'steering, tilt'},
  {id:'compass', name:'Compass', hint:'heading, yaw'},
  {id:'bar',     name:'Bar',     hint:'percentages'},
  {id:'level',   name:'Tank',    hint:'fuel, oil level'},
  {id:'thermo',  name:'Temp',    hint:'temperatures'},
  {id:'number',  name:'Number',  hint:'anything'},
  {id:'spark',   name:'Trend',   hint:'drift over time'},
  {id:'state',   name:'State',   hint:'gear, mode, faults'}
];

function makeWidget(c){
  switch(c.w){
    case 'gauge':   return dial(c, {vb:'0 0 200 132', cx:100, cy:86, r:60, a0:-120, a1:120, ticks:5});
    case 'arc':     return dial(c, {vb:'0 0 200 100', cx:100, cy:86, r:60, a0:-90, a1:90, ticks:4});
    case 'angle':   return dial(c, {vb:'0 0 200 104', cx:100, cy:88, r:60, a0:-80, a1:80, ticks:4, centre:true});
    case 'compass': return compass(c);
    case 'bar':     return bar(c, false);
    case 'level':   return bar(c, true);
    case 'thermo':  return thermo(c);
    case 'spark':   return spark(c);
    case 'state':   return pill(c);
    default:        return {node:null, set:function(){}};
  }
}

function sigName(ref){
  var dot = String(ref || '').lastIndexOf('.');
  return dot < 0 ? String(ref || '') : ref.slice(dot + 1);
}
function cellTitle(c){ return c.label || sigName(c.sig); }
</script>
)HTML";

/* ==========================================================================
 *  PART 4 - the application: tabs, the grid, customization, diagnostics.
 * ======================================================================== */
static const char PAGE_4[] PROGMEM = R"HTML(<script>
"use strict";
var TAB = 'dash', EDIT = false, cellObjs = {}, timers = [], fails = 0, seq = 0;
var LIVE = {};            /* Message.Signal -> latest text, for the editors  */
var lastTicket = 0, ARMED = false, ARMLEFT = 0, CYC = 0, CANTX = 1;

function postForm(url, obj){
  var b = Object.keys(obj).map(function(k){
    return encodeURIComponent(k) + '=' + encodeURIComponent(obj[k]);
  }).join('&');
  return fetch(url, {method:'POST',
    headers:{'Content-Type':'application/x-www-form-urlencoded'}, body:b});
}
function toast(title, msg, kind){
  var t = el('div', 'toast' + (kind ? ' ' + kind : ''));
  t.appendChild(el('b', null, title));
  t.appendChild(document.createTextNode(msg));
  q('toasts').appendChild(t);
  setTimeout(function(){
    t.style.opacity = 0;
    t.style.transition = 'opacity .3s';
    setTimeout(function(){ if(t.parentNode) t.remove(); }, 320);
  }, 4200);
}
function setDot(id, cls){ q(id).className = 'dot ' + cls; }

/* ---- tabs -------------------------------------------------------------- *
 * Only the visible tab is polled, and a backgrounded browser polls nothing.
 * The Dashboard needs exactly one request per update because /api/dash now
 * carries the health counters as well as the cell values - the two big tables
 * that make /api/status expensive are only on the Bus tab, which is the only
 * tab that shows them.                                                      */
var TABS = ['dash','bus','send','sdo','log'];
function showTab(name){
  if(TABS.indexOf(name) < 0) name = 'dash';
  TAB = name;
  /* In the address bar, so a tab can be bookmarked - "open the logger on the
     log" is a reasonable thing to want on a machine you visit often. */
  if(location.hash.slice(1) !== name) history.replaceState(null, '', '#' + name);
  TABS.forEach(function(n){ q('v_' + n).hidden = (n !== name); });
  Array.prototype.forEach.call(q('tabs').children, function(b){
    b.classList.toggle('on', b.dataset.tab === name);
  });
  /* The Send tab needs the frame map: a value whose input is "pick from the
     frame map's own names" cannot draw its list without it, and would silently
     fall back to a number box - which is the one input this feature exists to
     avoid. */
  if(name === 'send') loadDbc().then(renderSend);
  startPolls();
}
function stopPolls(){ timers.forEach(clearInterval); timers = []; }

/* One request per poll at a time. setInterval fires on the clock, not on the
   answer: at a 200 ms dashboard poll and a reply that takes 400 ms to 1.5 s
   (a weak link, a busy logger) the unanswered requests pile up in the browser
   until Chrome refuses new ones outright - net::ERR_INSUFFICIENT_RESOURCES,
   every fetch failing in a millisecond, and "connection lost" on a logger that
   was answering the whole time (soak 168, v2.1.20). A tick that finds its
   previous request still out is skipped; one stuck for 10 s is abandoned. */
var inFlight = {};
function polled(name, fn){
  return function(){
    /* Share logs running: the logger serves one request at a time, and the
       polls piling up behind each piece held its heap under the send gate -
       every piece then timed out (4 s) and a 210 KB log took 140 s. */
    if(s_sharing) return;
    var t = inFlight[name];
    if(t && Date.now() - t < 10000) return;
    inFlight[name] = Date.now();
    var done = function(){ inFlight[name] = 0; };
    var p = fn();
    if(p && p.then) p.then(done, done); else done();
  };
}
var pollDashG = polled('dash', function(){ return pollDash(); });
var pollStatusG = polled('status', function(){ return pollStatus(); });
var pollLogG = polled('log', function(){ return pollLog(); });

function startPolls(){
  stopPolls();
  if(document.hidden) return;

  if(TAB === 'dash'){
    /* While the grid is being customized nothing on it is showing a live value
       - the cells are placeholders being dragged around - so the fast poll is
       pointless work for the logger. Drop to a heartbeat that only keeps the
       health cards and the connection indicator honest. */
    pollDashG();
    timers.push(setInterval(pollDashG, EDIT ? 2000 : CFG.poll));
  } else if(TAB === 'bus'){
    pollStatusG();
    timers.push(setInterval(pollStatusG, 600));
  } else if(TAB === 'send'){
    pollDashG();
    timers.push(setInterval(pollDashG, 700));
  } else {
    pollLogG(); pollDashG();
    timers.push(setInterval(pollLogG, 700));
    timers.push(setInterval(pollDashG, 3000));
  }
}
document.addEventListener('visibilitychange', startPolls);

/* ---- building the grid ------------------------------------------------- */
function buildCell(slot){
  var c = CFG.cells[slot];
  var e = el('div', 'cell slot');
  e.dataset.slot = slot;

  if(!c){
    e.className = 'cell slot empty';
    e.appendChild(el('div', null, '+'));
    e.appendChild(el('div', null, 'Add a value'));
    return {el:e, empty:true};
  }

  var tools = el('div', 'tools');
  var bEdit = el('button', null, '✎'); bEdit.title = 'Edit this cell';
  var bDel  = el('button', null, '×'); bDel.title = 'Remove this cell';
  bEdit.dataset.act = 'edit'; bDel.dataset.act = 'del';
  tools.appendChild(bEdit); tools.appendChild(bDel);
  e.appendChild(tools);

  /* Badged only when it is NOT bus 1. On a dashboard where most cells come
     from one bus, marking every cell would be noise; marking the exceptions is
     the information. A one-bus dashboard looks exactly as it did. */
  if((c.b || 1) > 1){
    var badge = el('div', 'cbus', 'CAN ' + c.b);
    e.appendChild(badge);
  }

  e.appendChild(el('div', 'cname', cellTitle(c)));

  var w = makeWidget(c);
  var gfx = el('div', 'gfx');
  if(w.node) gfx.appendChild(w.node);
  else       e.classList.add('plain');   /* nothing drawn: the number IS the cell */
  e.appendChild(gfx);

  var val = el('div', 'cval' + (w.node && c.w !== 'state' ? '' : ' big'),
               c.w === 'state' ? '' : '--');
  if(c.w === 'state') val.style.display = 'none';
  e.appendChild(val);
  e.appendChild(el('div', 'cunit', c.w === 'state' ? '' : (c.unit || '')));

  return {el:e, w:w, val:val, unit:e.lastChild, cfg:c};
}

function renderGrid(){
  var g = q('grid');
  g.innerHTML = '';
  cellObjs = {};
  g.style.setProperty('--cols', CFG.cols);
  document.documentElement.style.setProperty('--tt',
    Math.max(120, Math.round(CFG.poll * 0.9)) + 'ms');

  var total = cellsCount(), used = [], i;
  for(i = 0; i < total; i++) if(CFG.cells[i]) used.push(i);

  /* In view mode a trailing row of empty slots is dead space, so the grid
     stops after the row holding the last cell. In customize mode every slot is
     there, because an empty one is where the next cell goes. */
  var show = total;
  if(!EDIT) show = used.length
    ? (Math.floor(used[used.length - 1] / CFG.cols) + 1) * CFG.cols : 0;

  for(i = 0; i < show; i++){
    var o = buildCell(i);
    if(o.empty && !EDIT) o.el.style.visibility = 'hidden';
    cellObjs[i] = o;
    g.appendChild(o.el);
  }

  q('emptyhint').hidden = (used.length > 0) || EDIT;
  q('colnum').textContent = CFG.cols;
  q('rownum').textContent = CFG.rows;
  q('dashnote').textContent = used.length
    ? used.length + (used.length === 1 ? ' value' : ' values') +
      ' · updating ' + (1000 / CFG.poll).toFixed(1) + ' times a second'
    : '';

  /* Rebuilding the grid leaves every cell showing "--" until the next poll,
     and in customize mode the next poll is up to two seconds away. Ask once,
     now: a structural change happens when somebody drops a cell or fills the
     grid, not on every frame, so this is one extra request per action. */
  if(EDIT && used.length) pollDash();
}

/* One poll's values. Touches nothing structural: a needle moves and one string
   changes, which is the whole update. */
function applyValues(v, f){
  Object.keys(cellObjs).forEach(function(k){
    var o = cellObjs[k], i = +k;
    if(!o || o.empty) return;

    var raw = (v && i < v.length) ? v[i] : null;
    var fresh = !!(f && f[i]);
    var c = o.cfg;

    if(raw === false){
      /* Configured, but this frame map has no such signal - which is what
         swapping SD cards looks like. Say so on the cell, rather than a dash
         that could equally mean "not arrived yet". */
      o.el.classList.add('miss');
      o.el.classList.remove('stale');
      o.val.textContent = 'unknown';
      o.val.className = 'cval big v-warn';
      o.val.style.display = '';
      if(o.unit) o.unit.textContent = 'not in this frame map';
      return;
    }
    o.el.classList.remove('miss');
    if(o.unit && c.w !== 'state') o.unit.textContent = c.unit || '';

    var num = (raw === null || raw === '') ? NaN : parseFloat(raw);
    var z = zoneOf(c, num);

    o.el.classList.toggle('stale', !fresh);
    if(c.w !== 'state'){
      o.val.textContent = isFinite(num) ? fmtVal(num, decOf(c)) : (raw ? raw : '--');
      o.val.className = 'cval' + (o.w.node ? '' : ' big') + ' v-' + z;
    }
    if(o.w.set) o.w.set(num, raw, z);
    if(c.sig) LIVE[(c.b || 1) + ':' + c.sig] = raw;
  });
}

/* ---- the health tiles, driven from either endpoint --------------------- *
 * /api/dash and /api/status carry the same counters under the same names, so
 * whichever tab is open paints these from whatever it was already fetching.  */
function paintHealth(d){
  q('conn').textContent = (d.ap ? 'Hotspot ' : 'Wi-Fi ') + d.ip;

  if(!d.sd){ setDot('d_sd','bad'); q('t_sd').textContent = 'NOT FOUND';
             q('s_sd').textContent = 'Insert a FAT32 card and restart'; }
  else if(d.sdErr && d.sdLostKb){ setDot('d_sd','bad'); q('t_sd').textContent = 'DATA LOST';
             q('s_sd').textContent = d.sdLostKb + ' KB not written - ' + d.sdFail + ' failed writes, ' + d.sdRec + ' recovered'; }
  else if(d.sdErr){ setDot('d_sd','warn'); q('t_sd').textContent = 'RECOVERED';
             q('s_sd').textContent = d.sdFail + ' failed write(s), all recovered - check the card wiring'; }
  else { setDot('d_sd','ok'); q('t_sd').textContent = 'READY';
             q('s_sd').textContent = d.sdType + ', ' + (d.sdMB/1024).toFixed(1) + ' GB'; }

  /* One card per controller. `d.can` is the ARRAY of them - both /api/status
     and the dashboard poll carry the same shape, so this runs unchanged on
     either. */
  var buses = d.can || [];
  for(var bi = 0; bi < buses.length; bi++){
    var b = buses[bi], n = bi + 1;
    var dot = 'd_c' + n, big = 't_c' + n, sub = 's_c' + n, bar = 'bar_c' + n;
    if(!q(dot)) continue;

    if(!b.on){
      /* Two different reasons a controller is not here, and they need
         different messages: compiled out is a decision, no answer is a
         wiring check. Telling somebody with an unplugged module that it is
         "disabled in config.h" sends them to the wrong file. */
      setDot(dot, b.en ? 'bad' : 'warn');
      q(big).textContent = b.en ? 'NOT DETECTED' : 'OFF';
      q(sub).textContent = b.en
        ? 'No controller answered - check this module, or set CAN' + n +
          '_ENABLED 0'
        : 'Disabled in config.h - running as a single-bus logger';
      q(bar).style.width = '0%'; continue;
    }
    if(b.intStuck){
      /* The worst failure this logger has, because it is silent: frames still
         arrive, just ninety percent fewer of them. */
      setDot(dot,'bad'); q(big).textContent = 'INT NOT FIRING';
      q(sub).textContent = 'On the fallback poll - check this bus\'s INT wire';
    } else if(!b.alive){
      setDot(dot,'bad'); q(big).textContent = 'NO DATA';
      q(sub).textContent = 'Check the wiring, bit rate and this module\'s crystal';
    } else {
      setDot(dot,'ok');
      q(big).textContent = b.fps.toLocaleString() + ' /s';
      q(sub).textContent = b.load + '% load \u00b7 irq ' + b.irq.toLocaleString() +
                           '/s \u00b7 INT ' + (b.intLevel ? 'idle high' : 'asserted') +
                           (b.dbc ? '' : ' \u00b7 raw');
    }

    var L = b.alive ? b.load : 0, eb = q(bar);
    eb.style.width = Math.min(L, 100) + '%';
    eb.style.background = L < 60 ? 'var(--ok)' : (L < 80 ? 'var(--warn)' : 'var(--bad)');
  }

  /* "on either bus" is a lie on a logger with one module fitted, and it is
     the kind of lie that makes somebody go looking for hardware they never
     installed. Counted from what actually answered. */
  var liveBuses = 0;
  for(var li = 0; li < buses.length; li++) if(buses[li].on) liveBuses++;

  if(!d.lost){ setDot('d_lost','ok'); q('t_lost').textContent = 'ALL GOOD';
               q('s_lost').textContent = 'No frames lost on ' +
                 (liveBuses > 1 ? 'either bus' : 'the bus') + ' - up to ' +
                 d.risk + ' ms at risk if power is cut'; }
  else {
    /* A FLOOR, and it says so. The queue-drop half is exact - it counts frames
       - but a controller's overflow flags are sticky and say only THAT a frame
       was lost, never how many. Broken out per bus, because "which one" is the
       first thing anyone needs to know. */
    setDot('d_lost','bad');
    q('t_lost').textContent = '\u2265 ' + d.lost + ' LOST';
    var parts = [];
    if(d.qDrop) parts.push(d.qDrop + ' the writer could not keep up with (exact)');
    for(var k = 0; k < buses.length; k++){
      if(buses[k].ovfEv) parts.push('CAN' + (k+1) + ': ' + buses[k].ovfEv +
        ' controller overflow(s), each costing at least one frame and usually more');
    }
    q('s_lost').textContent = parts.length ? parts.join(' \u00b7 ')
                                           : 'Some frames could not be saved';
  }

  /* Drain time against the 200 us deadline. Shown always, not only when it has
     gone wrong: the margin is the claim, so it should be visible while it
     holds rather than appearing only once it does not. */
  if(q('cocard')){
    if(d.coState === undefined){
      q('cocard').hidden = true;
    } else {
      q('cocard').hidden = false;
      q('t_co').textContent = d.coState;
      // "6/6 written" is the whole diagnosis when a sensor stays quiet: all six
      // and still nothing means the node is wrong, fewer than six means it did
      // not accept its configuration.
      q('s_co').textContent = 'node ' + d.coNode + ' \u00b7 ' +
        d.coSdo + '/' + d.coSdoN + ' objects written';
      setDot('d_co', d.coState === 'running'
                       ? (d.coSdo === d.coSdoN ? 'ok' : 'warn')
                       : 'warn');
    }
  }

  /* System health: is the logger keeping up with whatever is connected?
     Every input is a share of a fixed resource, so the verdict does not
     depend on how many sensors there are or how fast they send:
       frame queue  - every stall anywhere (CPU, card, Wi-Fi) becomes depth
       core 1 idle  - what is left after reading, decoding and writing
       data lost    - controller overflow, queue drops, card bytes
       card faults  - failed writes, even recovered ones
     The meter is the busiest of the first two. */
  if(q('t_drain')){
    var qp = d.qLen ? Math.round(100 * (d.qPeak || 0) / d.qLen) : 0;
    var busy = d.idle !== undefined ? Math.round(100 - d.idle / 10) : 0;
    var use = Math.max(qp, busy), lost = (d.lost || 0) + (d.sdLostKb || 0);
    var lvl, word;
    if(lost){ lvl = 'bad'; word = 'DATA LOST'; }
    else if(qp >= 80 || busy >= 95){ lvl = 'bad'; word = 'AT RISK'; }
    else if(d.sdFail){ lvl = 'warn'; word = 'CARD FAULT'; }
    else if(qp >= 50 || busy >= 85){ lvl = 'warn'; word = 'TIGHT'; }
    else { lvl = 'ok'; word = 'HEALTHY'; }
    q('t_drain').textContent = word;
    var hparts = ['queue peak ' + qp + '%', 'core 1 busy ' + busy + '%'];
    if(d.cpu0 !== undefined) hparts.push('core 0 busy ' + Math.round(d.cpu0 / 10) + '%');
    if(lost) hparts.unshift((d.lost ? d.lost + ' frame(s)' : '') +
      (d.lost && d.sdLostKb ? ' + ' : '') + (d.sdLostKb ? d.sdLostKb + ' KB' : '') + ' lost');
    if(d.sdFail) hparts.push(d.sdFail + ' card write(s) failed, last at ' +
      hms(d.sdFailAt || 0) + ': ' + d.sdFailGot + ' of ' + d.sdFailWant +
      ' B in ' + Math.round((d.sdFailUs || 0) / 1000) + ' ms' +
      (d.sdRec >= d.sdFail ? ', recovered' : ''));
    else if(d.wrMax) hparts.push('slowest card write ' + Math.round(d.wrMax / 1000) + ' ms');
    q('s_drain').textContent = hparts.join(' · ');
    hdetRefresh();
    setDot('d_drain', lvl);
    var db = q('drainbar');
    db.style.width = Math.min(use, 100) + '%';
    db.style.background = 'var(--' + lvl + ')';
  }

  if(d.rec){
    setDot('d_rec','ok rec');
    q('t_rec').textContent = 'REC  ' + hms(d.elapsed);
    q('s_rec').textContent = d.file + '  -  ' + d.rows.toLocaleString() + ' rows, ' +
                             (d.kb/1024).toFixed(1) + ' MB';
    q('btn').textContent = 'STOP'; q('btn').className = 'stop';
  } else if(d.pf){
    setDot('d_rec','bad');
    q('t_rec').textContent = 'POWER LOSS';
    q('s_rec').textContent = d.file + ' was closed safely - press START for a new file';
    q('btn').textContent = 'START'; q('btn').className = 'start';
  } else {
    setDot('d_rec','warn');
    q('t_rec').textContent = 'STOPPED';
    q('s_rec').textContent = 'Nothing is being saved';
    q('btn').textContent = 'START'; q('btn').className = 'start';
  }

  /* Free heap AND the largest block, because they fail apart: the radio and
     the page both need one big allocation, and this board has refused to start
     Wi-Fi with 80 KB free because no single block was big enough. `low` is the
     worst that block has been since boot, so a squeeze that has since
     recovered still shows. */
  q('s_up').textContent = 'up ' + hms(Math.floor(d.up/1000)) + ', ' +
        Math.round(d.heap/1024) + ' KB free' +
        (d.heapMax === undefined ? '' :
           ' \u00b7 block ' + Math.round(d.heapMax/1024) + ' KB' +
           ' \u00b7 low ' + Math.round(d.heapLow/1024) + ' KB') +
        (d.web === undefined ? '' : ' \u00b7 web ' + d.web + '/s');
  q('foot').textContent = d.fw;
}

/* ---- polling ----------------------------------------------------------- */
function pollDash(){
  return fetch('/api/dash').then(function(r){ return r.json(); }).then(function(d){
    fails = 0;
    if(GEN !== 0 && d.gen !== GEN && !EDIT){
      GEN = d.gen;
      loadCfg();            /* somebody saved from another browser */
      return;
    }
    GEN = d.gen;
    if(d.max) MAXCELLS = d.max;
    if(d.poll && d.poll !== CFG.poll && !EDIT){ CFG.poll = d.poll; startPolls(); }

    paintHealth(d);
    applyValues(d.v, d.f);

    ARMED = !!d.arm;
    ARMLEFT = d.armLeft || 0;
    CYC = d.cyc || 0;
    CANTX = d.canTx;
    paintArm();
    if(TAB === 'send') paintSendState();

    (d.tx || []).forEach(function(o){
      if(o.t <= lastTicket) return;
      lastTicket = o.t;
      var ok = (o.s === 0);
      toast(ok ? 'Sent' : 'Not sent',
            o.id + ' — ' + o.m +
            (o.c ? ' (the value was clamped to what the signal can hold)' : '') +
            (!ok && o.tec ? ' [TEC ' + (o.tec > 0 ? '+' : '') + o.tec + ']' : ''),
            ok ? 'ok' : 'bad');
    });
  }).catch(function(){
    if(++fails > 2) q('conn').textContent = 'connection lost';
  });
}

function paintIds(list){
  var body = q('ids'), html = '', i;
  for(i = 0; i < list.length; i++){
    var e2 = list[i];
    html += '<tr class="' + (e2.k ? '' : 'un') + '"><td class="mono">' + esc(e2.id) +
            '</td><td class="mono">' + esc(e2.d) + '</td><td>' +
            e2.n.toLocaleString() + '</td><td>' + e2.r + '/s</td><td>' +
            (e2.k ? 'yes' : 'raw') + '</td></tr>';
  }
  body.innerHTML = html || '<tr><td colspan="5">nothing received yet</td></tr>';
}

function paintSigs(list, mapped, bus){
  var body = q('sigs'), html = '', i;
  for(i = 0; i < list.length; i++){
    var e2 = list[i];
    /* Keyed by bus as well as by name. Two buses routinely carry a message of
       the same name, and a shared key would have one bus's value quietly
       overwriting the other's on every poll - including on the dashboard. */
    LIVE[bus + ':' + e2.m + '.' + e2.s] = e2.v;
    html += '<tr><td class="c1 ell" title="' + esc(e2.m) + '">' + esc(e2.m) +
            '</td><td class="c2 ell" title="' + esc(e2.s) + '">' + esc(e2.s) +
            '</td><td class="c3 num mono">' + esc(e2.v) +
            '</td><td class="c4">' + esc(e2.u) + '</td></tr>';
  }
  if(!html){
    html = '<tr><td colspan="4">' + (mapped
      ? 'no mapped frame has arrived yet'
      : 'no frame map on the card - see the raw frames below') + '</td></tr>';
  }
  body.innerHTML = html;
}

function pollStatus(){
  return fetch('/api/status?bus=' + BUS).then(function(r){ return r.json(); }).then(function(d){
    fails = 0;
    paintHealth(d);

    /* Every bus's live values are absorbed on every poll, whichever one the
       tables are showing: a dashboard cell reads from LIVE, and a cell bound to
       CAN 2 must keep updating while the operator is looking at CAN 1. */
    var all = d.can || [];
    for(var i = 0; i < all.length; i++) paintLive(all[i].b, all[i].sig || []);

    var b = all[BUS - 1];
    if(!b){ return; }

    paintSigs(b.sig || [], b.dbc, b.b);
    q('s_sigs').textContent = b.dbc
      ? ('CAN ' + b.b + ' frame map: ' + b.dbcMsg + ' messages, ' + b.dbcSig +
         ' signals' + (b.sigMore ? '  -  showing the first ' + b.sig.length : ''))
      : ('no frame map for CAN ' + b.b +
         ' - upload one to decode this bus in real time');

    paintIds(b.ids || []);
    q('s_ids').textContent = b.idMore
      ? 'more identifiers are on CAN ' + b.b + ' than the table tracks - all of ' +
        'them are still recorded'
      : 'every identifier seen on CAN ' + b.b + ' since the recording started';

    q('s_buspick').textContent = all.map(function(x){
      return 'CAN ' + x.b + ': ' + (x.on ? (x.kbps + ' kbit/s, ' +
             (x.alive ? x.fps.toLocaleString() + ' frames/s' : 'quiet'))
             : (x.en ? 'not detected' : 'off'));
    }).join('   \u00b7   ');
  }).catch(function(){ if(++fails > 2) q('conn').textContent = 'connection lost'; });
}

/* Fills LIVE for one bus without touching the DOM. Split out from paintSigs so
   the values of the bus that is NOT on screen still reach the dashboard. */
function paintLive(bus, list){
  for(var i = 0; i < list.length; i++){
    LIVE[bus + ':' + list[i].m + '.' + list[i].s] = list[i].v;
  }
}

function pollLog(){
  return fetch('/api/log?since=' + seq).then(function(r){ return r.json(); })
    .then(function(d){
      seq = d.seq;
      if(!d.lines.length) return;
      var t = q('term');
      var atBottom = t.scrollHeight - t.scrollTop - t.clientHeight < 40;
      for(var i = 0; i < d.lines.length; i++){
        var s = d.lines[i], div = el('div');
        var m = s.match(/^\[[^\]]*\]\s(\w)\s/);
        div.className = m ? m[1] : '';
        div.textContent = s;
        t.appendChild(div);
      }
      while(t.childNodes.length > 300) t.removeChild(t.firstChild);
      if(atBottom) t.scrollTop = t.scrollHeight;
    }).catch(function(){});
}

/* ---- saving ------------------------------------------------------------ */
/* An edit reaches the logger by itself, shortly after you stop making it.
 *
 * This is not only about not losing work. The dashboard's VALUES come from the
 * logger, which renders them from the layout it holds - handleDash() walks
 * g_dash, and nothing in this page. So a cell the logger has not been told
 * about shows nothing at all, and an editing session that never reaches it is
 * one where half the screen stays blank. There was a Save button here for one
 * release and that was exactly its effect: the dashboard only came alive once
 * you found the button.
 *
 * The delay is what keeps it cheap. Dragging a cell across the grid is one
 * write when you let go, not one per frame. */
var saveTimer = null;
function markDirty(){
  clearTimeout(saveTimer);
  saveTimer = setTimeout(saveCfg, 1200);
}
function saveCfg(){
  clearTimeout(saveTimer);
  return fetch('/api/dash/cfg', {method:'POST', body:dumpCfg()})
    .then(function(r){ return r.json(); })
    .then(function(d){
      GEN = d.gen;
      if(!d.ok) toast('Not saved', 'The logger could not store the layout', 'bad');
      else if(d.missing) toast('Saved',
        d.missing + ' cell(s) name a signal this frame map does not have', 'bad');
    })
    .catch(function(){ toast('Not saved', 'The logger did not answer', 'bad'); });
}
function loadCfg(){
  return fetch('/api/dash/cfg').then(function(r){ return r.text(); })
    .then(function(t){
      CFG = parseCfg(t);
      renderRoleBtn();
      renderGrid();
      renderSend();
      startPolls();
    });
}
function loadDbc(bus, force){
  bus = bus || EDBUS;
  EDBUS = bus;
  if(DBCS[bus - 1] && !force){ DBC = DBCS[bus - 1]; return Promise.resolve(); }
  return fetch('/api/signals?bus=' + bus).then(function(r){ return r.json(); })
    .then(function(d){ DBCS[bus - 1] = d; DBC = d; });
}

/* Point the editor at another bus and redraw whatever it is showing. Used by
   the bus selector inside the cell and setpoint dialogs. */
function useDbc(bus, after){
  return loadDbc(bus, false).then(function(){ if(after) after(); });
}

/* ---- customize mode ---------------------------------------------------- */
function setEdit(on){
  EDIT = on;
  document.body.classList.toggle('edit', on);
  q('editbar').hidden = !on;
  q('viewbar').hidden = on;
  if(on) loadDbc(BUS);
  renderGrid();
  startPolls();
  if(!on) saveCfg();          /* leaving the editor is a decision */
}
function step(which, by){
  var lim = which === 'cols' ? 6 : 8;
  var v = Math.max(1, Math.min(lim, CFG[which] + by));
  if(v === CFG[which]) return;
  CFG[which] = v;
  renderGrid();
  markDirty();
}

/* Drag and drop on pointer events rather than the HTML5 drag API, which does
   not fire on touch at all - and this page is used on a phone at least as often
   as on a laptop. */
var drag = null;
function ghostTo(e){
  if(!drag) return;
  drag.ghost.style.left = e.clientX + 'px';
  drag.ghost.style.top  = e.clientY + 'px';
}
q('grid').addEventListener('pointerdown', function(e){
  if(!EDIT || e.button > 0) return;
  var cell = e.target.closest ? e.target.closest('.cell.slot') : null;
  if(!cell) return;

  var act = e.target.closest('[data-act]');
  if(act){
    var s = +cell.dataset.slot;
    if(act.dataset.act === 'edit') openEditor(s);
    else { removeCell(s); renderGrid(); markDirty(); }
    return;
  }

  var slot = +cell.dataset.slot;
  if(!CFG.cells[slot]){ openEditor(slot); return; }

  e.preventDefault();
  var r = cell.getBoundingClientRect();
  var ghost = cell.cloneNode(true);
  ghost.id = 'ghost';
  ghost.className = 'cell';
  ghost.style.width = r.width + 'px';
  ghost.style.height = r.height + 'px';
  document.body.appendChild(ghost);
  cell.classList.add('lift');

  drag = {from:slot, cell:cell, ghost:ghost, over:null, moved:false};
  ghostTo(e);
  try { cell.setPointerCapture(e.pointerId); } catch(err){}
});
document.addEventListener('pointermove', function(e){
  if(!drag) return;
  drag.moved = true;
  ghostTo(e);
  var t = document.elementFromPoint(e.clientX, e.clientY);
  var over = (t && t.closest) ? t.closest('.cell.slot') : null;
  if(drag.over && drag.over !== over) drag.over.classList.remove('over');
  if(over && over !== drag.cell){ over.classList.add('over'); drag.over = over; }
  else drag.over = null;
});
document.addEventListener('pointerup', function(e){
  if(!drag) return;
  var dg = drag; drag = null;
  dg.ghost.remove();
  dg.cell.classList.remove('lift');

  if(dg.over){
    dg.over.classList.remove('over');
    var to = +dg.over.dataset.slot;
    /* A swap, not an insert: whatever was there moves to where this came from,
       so nothing is ever silently overwritten. */
    var a = CFG.cells[dg.from], b = CFG.cells[to];
    if(b) CFG.cells[dg.from] = b; else delete CFG.cells[dg.from];
    CFG.cells[to] = a;
    renderGrid();
    markDirty();
  } else if(!dg.moved){
    openEditor(dg.from);
  }
});

/* Lay the bus out automatically - the fastest route from a fresh logger to a
   dashboard worth looking at, and what makes the whole feature discoverable. */
/* Two ways to fill the grid, because there are two situations.

   'map'  - at a desk, before going out, with a frame map loaded and no bus
            anywhere. Lays out what the file DESCRIBES, in file order, as far
            as the grid goes. Nothing has to be connected for this to work.
   'bus'  - standing at the machine with traffic running. Same list, but the
            signals actually arriving are placed first, and the ones that are
            only in the file are capped, because a grid full of cells that will
            never update is worse than a small one where everything moves.

   Both end at the same place: a starting point you then drag around. */
function fillCells(source){
  var jobs = [loadDbc()];
  if(source === 'bus'){
    jobs.push(fetch('/api/status').then(function(r){ return r.json(); }));
  }
  return Promise.all(jobs).then(function(res){
    var live = {};
    if(source === 'bus'){
      (res[1].sig || []).forEach(function(s){ live[s.m + '.' + s.s] = 1; });
    }

    if(!DBC.m.length){
      toast('No frame map', 'Put a .dbc on the card as /frames.dbc, or add '
            + 'cells one at a time', 'bad');
      return;
    }

    var taken = {};
    Object.keys(CFG.cells).forEach(function(k){ taken[CFG.cells[k].sig] = 1; });

    var pick = [], skipped = 0;
    DBC.m.forEach(function(m){
      /* A message this logger is the one transmitting is a command, not a
         reading: its "value" is whatever we last wrote. */
      if(CFG.role && m.tx === CFG.role){ skipped++; return; }
      m.s.forEach(function(s){
        var ref = m.n + '.' + s.n;
        if(!taken[ref]) pick.push({ref:ref, s:s, live:live[ref] ? 1 : 0});
      });
    });
    if(source === 'bus'){
      /* stable: equal keys keep frame-map order, so the result is repeatable */
      pick.sort(function(a, b){ return b.live - a.live; });
    }

    var room  = Math.min(MAXCELLS, CFG.cols * 8);
    var slot = 0, added = 0, seen = 0;
    pick.forEach(function(p){
      while(CFG.cells[slot]) slot++;
      if(slot >= room) return;
      if(source === 'bus' && p.live) seen++;
      if(source === 'bus' && added >= 12 && !p.live) return;
      CFG.cells[slot] = cellFromSignal(p.ref, p.s);
      added++;
    });

    var keys = Object.keys(CFG.cells).map(Number);
    if(keys.length){
      var need = Math.ceil((Math.max.apply(null, keys) + 1) / CFG.cols);
      if(need > CFG.rows) CFG.rows = Math.min(8, need);
    }
    renderGrid();
    markDirty();

    if(!added){
      toast('Nothing to add', 'Every signal in the frame map is already on the '
            + 'dashboard', 'ok');
    } else if(source === 'bus'){
      toast('Filled from the bus', added + ' cell(s) added, ' + seen
            + ' of them arriving right now — drag them around, or tap one to '
            + 'change how it is drawn', 'ok');
    } else {
      toast('Filled from the frame map', added + ' cell(s) added'
            + (skipped ? ', ' + skipped + ' message(s) ' + CFG.role
                       + ' sends left for the Send tab' : '')
            + ' — drag them around, or tap one to change how it is drawn', 'ok');
    }
  });
}

/* What a signal should look like, before anyone has said otherwise. */
function guessWidget(ref, s){
  var n = sigName(ref).toLowerCase(), u = (s.u || '').toLowerCase();
  if(s.v && s.v.length) return 'state';
  if(s.b === 1) return 'state';
  if(/temp|coolant|therm/.test(n) || /^(degc|degf|c|f|k|°c|°f)$/.test(u)) return 'thermo';
  if(/level|tank|fuel|soc|charge|volume/.test(n)) return 'level';
  if(/head|yaw|course|bearing|azimuth|crank/.test(n)) return 'compass';
  if(/angle|steer|tilt|roll|pitch|articul|slope/.test(n)) return 'angle';
  if(/press/.test(n) || /^(bar|psi|kpa|mpa|pa)$/.test(u)) return 'arc';
  if(/speed|rpm|flow|revs|velocity/.test(n) ||
     /^(km\/h|kph|mph|m\/s|rpm|l\/min|l\/h|min-1)$/.test(u)) return 'gauge';
  if(u === '%' || u === 'pct') return 'bar';
  if(/^(deg|°|rad)$/.test(u)) return (s.lo < 0 && s.r) ? 'angle' : 'compass';
  return 'number';
}
/* SteeringAngle -> "Steering angle". The title has to be WRITTEN DOWN rather
   than left empty and derived at draw time: an empty label meant reopening a
   cell showed a blank Title box under a cell that plainly had a title. */
function prettyName(ref){
  var n = sigName(ref).replace(/[_.]+/g, ' ')
                      .replace(/([a-z0-9])([A-Z])/g, '$1 $2')
                      .replace(/\s+/g, ' ').trim();
  return n ? n.charAt(0).toUpperCase() + n.slice(1).toLowerCase() : n;
}
function cellFromSignal(ref, s){
  var lo = s.r ? s.lo : s.blo, hi = s.r ? s.hi : s.bhi;
  /* A 32-bit counter's true limits are in the billions, which draws a gauge
     that never moves. Anything that wide is shown as a number instead. */
  if(!isFinite(lo) || !isFinite(hi) || hi - lo > 1e7){ lo = 0; hi = 100; }
  return {
    w: guessWidget(ref, s), sig: ref, label: prettyName(ref), unit: s.u || '',
    lo: lo, hi: hi, dec: isFinite(s.d) ? Math.min(s.d, 3) : null,
    warn: null, crit: null, lowbad: 0
  };
}
</script>
)HTML";

/* ==========================================================================
 *  PART 4b - the SDO tool.
 *
 *  Three primitives and no device knowledge: read an object, write an object,
 *  read a node's TPDO mapping. Everything a particular device needs is a
 *  sequence somebody writes into /canopen.txt; what belongs here is only what
 *  is the same on every CANopen node.
 * ======================================================================== */
static const char PAGE_4B[] PROGMEM = R"HTML(<script>
var SDOPOLL = null;

function sdNum(id, dflt){
  var t = (q(id).value || '').trim();
  if(!t) return dflt;
  var v = parseInt(t, t.slice(0,2).toLowerCase() === '0x' ? 16 : 10);
  return isFinite(v) ? v : dflt;
}
function hex(v, w){
  var t = (v >>> 0).toString(16).toUpperCase();
  while(t.length < (w || 0)) t = '0' + t;
  return '0x' + t;
}

/* CiA 301 abort codes worth naming. The rest are shown as the code, because
   the code IS the diagnosis and inventing prose for it would lose it. */
function abortText(a){
  if(a === 0x05040001) return 'the node did not recognise the command';
  if(a === 0x06010002) return 'read-only';
  if(a === 0x06020000) return 'no such object';
  if(a === 0x06090011) return 'no such sub-index';
  if((a & 0xFFFFFFF0) === 0x06070010) return 'wrong length for that object';
  if(a === 0x08000020) return 'the node refused it in its current state';
  return hex(a, 8);
}

function sdShow(d){
  var out = q('sd_out');
  if(d.busy){ out.textContent = 'working... ' + d.done + ' of ' + d.steps; return; }
  if(!d.steps){ out.textContent = 'Nothing read yet.'; return; }

  var lines = [];
  d.r.forEach(function(e){
    var what = hex(e.ix, 4) + ':' + hex(e.sub, 2).slice(2);
    if(e.st === 1)      lines.push(what + '  =  ' + e.v + '   (' + hex(e.v) + ')');
    else if(e.st === 2) lines.push(what + '  refused: ' + abortText(e.abort));
    else                lines.push(what + '  no answer');
  });
  out.innerHTML = '<pre style="margin:0;white-space:pre-wrap">'
                + esc(lines.join('\n')) + '</pre>';
  if(d.kind === 2) sdBuildDbc(d);
}

/* What the node said it sends, as frame-map lines. The signal names are
   positional on purpose: only the device's documentation knows what the
   objects mean, and a made-up name that looks meaningful is worse than one
   that obviously is not. */
function sdBuildDbc(d){
  var by = {};
  d.r.forEach(function(e){
    if(e.st !== 1) return;
    var n = (e.ix & 0xFF);
    if(e.ix >= 0x1800 && e.ix <= 0x18FF){
      by[n] = by[n] || {map:[]};
      if(e.sub === 1) by[n].cob = e.v;
    } else if(e.ix >= 0x1A00 && e.ix <= 0x1AFF){
      by[n] = by[n] || {map:[]};
      if(e.sub === 0) by[n].count = e.v;
      else if(e.sub >= 1 && e.v) by[n].map[e.sub - 1] = e.v;
    }
  });

  var txt = [];
  Object.keys(by).sort(function(a,b){ return a - b; }).forEach(function(n){
    var t = by[n];
    /* Bit 31 set means the TPDO is disabled; nothing is sent, so nothing to
       describe. */
    if(t.cob === undefined || (t.cob & 0x80000000)) return;
    var id = t.cob & 0x7FF, bit = 0, sigs = [];
    (t.map || []).slice(0, t.count === undefined ? 8 : t.count)
      .forEach(function(w){
        if(!w) return;
        var ix = (w >>> 16) & 0xFFFF, sub = (w >>> 8) & 0xFF, bits = w & 0xFF;
        if(!bits) return;
        sigs.push(' SG_ N' + d.node + '_TPDO' + (+n + 1) + '_'
                  + hex(ix, 4).slice(2) + '_' + hex(sub, 2).slice(2)
                  + ' : ' + bit + '|' + bits + '@1+ (1,0) [0|0] "" Vector__XXX');
        bit += bits;
      });
    if(!sigs.length) return;
    txt.push('BO_ ' + id + ' N' + d.node + '_TPDO' + (+n + 1) + ': '
             + Math.ceil(bit / 8) + ' Vector__XXX');
    txt.push(sigs.join('\n'));
    txt.push('');
  });

  q('sd_dbc').hidden = txt.length === 0;
  q('sd_dbctext').value = txt.join('\n');
}

function sdPoll(){
  fetch('/api/sdo').then(function(r){ return r.json(); }).then(function(d){
    sdShow(d);
    if(!d.busy && SDOPOLL){ clearInterval(SDOPOLL); SDOPOLL = null; }
  }).catch(function(){});
}
function sdWatch(){
  if(SDOPOLL) clearInterval(SDOPOLL);
  SDOPOLL = setInterval(sdPoll, 400);
  sdPoll();
}
function sdSend(url, args){
  q('sd_dbc').hidden = true;
  postForm(url, args).then(function(r){ return r.json(); }).then(function(d){
    if(!d.ok){ toast('Not started', d.err || 'refused', 'bad'); return; }
    sdWatch();
  }).catch(function(){ toast('Not started', 'the logger did not answer', 'bad'); });
}

q('sd_read').onclick = function(){
  sdSend('/api/sdo/read', {node:sdNum('sd_node',1), index:sdNum('sd_ix',0),
                           sub:sdNum('sd_sub',0)});
};
q('sd_map').onclick = function(){
  sdSend('/api/sdo/mapping', {node:sdNum('sd_node',1), count:4});
};
q('sd_write').onclick = function(){
  var n = sdNum('sd_node',1), ix = sdNum('sd_ix',0), sb = sdNum('sd_sub',0);
  if(!confirm('Write ' + sdNum('sd_val',0) + ' to ' + hex(ix,4) + ':'
              + hex(sb,2).slice(2) + ' on node ' + n + '?\n\n'
              + 'This changes the device, and some objects are stored in the '
              + 'node\'s own memory and survive a power cycle.')) return;
  sdSend('/api/sdo/write', {node:n, index:ix, sub:sb,
                            len:parseInt(q('sd_len').value,10),
                            value:sdNum('sd_val',0)});
};
</script>
)HTML";

/* ==========================================================================
 *  PART 5 - the cell editor, the transmit view, and start-up.
 * ======================================================================== */
static const char PAGE_5[] PROGMEM = R"HTML(<script>
"use strict";
var edSlot = -1, edCfg = null, edPicked = false;

/* Small glyphs for the style picker. Drawn separately from the real widgets
   rather than rendered small: a gauge at 60 by 38 pixels is a smudge with
   unreadable tick labels, and the point of a picker is recognisability. */
function miniIcon(id){
  var g = sv('svg', {viewBox:'0 0 60 38'});
  function p(path, o){
    var a = {d:path, fill:'none', stroke:'currentColor', 'stroke-width':3,
             'stroke-linecap':'round'}, k;
    if(o) for(k in o) a[k] = o[k];
    g.appendChild(sv('path', a));
  }
  function r(x, y, w, h, o){
    var a = {x:x, y:y, width:w, height:h, rx:Math.min(w,h)/2,
             fill:'currentColor'}, k;
    if(o) for(k in o) a[k] = o[k];
    g.appendChild(sv('rect', a));
  }
  switch(id){
    case 'gauge':
      p('M12 30 A18 18 0 1 1 48 30', {opacity:.35});
      p('M12 30 A18 18 0 0 1 22 14', {stroke:'var(--acc)'});
      p('M30 30 L38 18', {'stroke-width':2.4}); break;
    case 'arc':
      p('M10 28 A20 20 0 0 1 50 28', {opacity:.35});
      p('M10 28 A20 20 0 0 1 26 9', {stroke:'var(--acc)'});
      p('M30 28 L30 12', {'stroke-width':2.4}); break;
    case 'angle':
      p('M10 28 A20 20 0 0 1 50 28', {opacity:.35});
      p('M30 8 A20 20 0 0 1 46 17', {stroke:'var(--acc)'});
      p('M30 28 L41 14', {'stroke-width':2.4});
      p('M30 8 L30 13', {'stroke-width':2, opacity:.8}); break;
    case 'compass':
      g.appendChild(sv('circle', {cx:30, cy:19, r:15, fill:'none',
        stroke:'currentColor', 'stroke-width':3, opacity:.35}));
      p('M30 19 L38 8', {stroke:'var(--acc)'});
      p('M30 19 L25 27', {'stroke-width':2.4, opacity:.6}); break;
    case 'bar':
      r(8, 14, 44, 11, {opacity:.45});
      r(8, 14, 27, 11, {fill:'var(--acc)'}); break;
    case 'level':
      r(22, 5, 16, 29, {opacity:.45});
      g.appendChild(sv('rect', {x:22, y:19, width:16, height:15, rx:5,
        fill:'var(--acc)'})); break;
    case 'thermo':
      r(26, 4, 8, 20, {opacity:.35});
      g.appendChild(sv('rect', {x:27.5, y:13, width:5, height:12,
        fill:'var(--acc)'}));
      g.appendChild(sv('circle', {cx:30, cy:28, r:7, fill:'var(--acc)'})); break;
    case 'number': {
      var t = sv('text', {x:30, y:26, 'text-anchor':'middle', 'font-size':19,
        'font-weight':700, fill:'currentColor'});
      t.textContent = '42'; g.appendChild(t); break; }
    case 'spark':
      p('M8 26 L17 18 L24 22 L32 10 L40 16 L52 7',
        {stroke:'var(--acc)', 'stroke-width':2.6}); break;
    case 'state':
      r(11, 11, 38, 17, {fill:'var(--acc)', opacity:.75}); break;
  }
  return g;
}

function renderWidgetPicker(){
  var box = q('wpick');
  box.innerHTML = '';
  WIDGETS.forEach(function(w){
    var b = el('button');
    b.type = 'button';
    b.title = w.name + ' — ' + w.hint;
    b.className = (edCfg.w === w.id) ? 'on' : '';
    b.appendChild(miniIcon(w.id));
    b.appendChild(el('span', null, w.name));
    b.onclick = function(){
      edCfg.w = w.id;
      edPicked = true;
      renderWidgetPicker();
      applyFieldVisibility();
      refreshPreview();
    };
    box.appendChild(b);
  });
}

function findSig(ref){
  var out = null;
  DBC.m.forEach(function(m){
    m.s.forEach(function(s){ if(m.n + '.' + s.n === ref) out = s; });
  });
  return out;
}

function renderSignalList(filter){
  var box = q('slist');
  box.innerHTML = '';
  var f = (filter || '').toLowerCase(), shown = 0;

  DBC.m.forEach(function(m){
    m.s.forEach(function(s){
      var ref = m.n + '.' + s.n;
      if(f && ref.toLowerCase().indexOf(f) < 0 &&
         (s.u || '').toLowerCase().indexOf(f) < 0) return;
      if(shown >= 300) return;
      shown++;

      var row = el('div', 'row' + (edCfg.sig === ref ? ' on' : ''));
      var nm = el('div', 'sn', s.n);
      nm.title = ref;
      row.appendChild(nm);
      row.appendChild(el('div', 'sm', m.n + (s.u ? ' · ' + s.u : '')));
      var lk = edBus() + ':' + ref;
      row.appendChild(el('div', 'sv',
        LIVE[lk] !== undefined && LIVE[lk] !== '' ? LIVE[lk] : ''));
      row.onclick = function(){ chooseSignal(ref, s); };
      if(edCfg.sig === ref) box._sel = row;
      box.appendChild(row);
    });
  });

  /* The chosen row carries a highlight, but in a list of three hundred signals
     a highlight nobody can see reads as "nothing is selected". */
  if(box._sel){
    box.scrollTop = Math.max(0, box._sel.offsetTop - box.clientHeight / 2
                                + box._sel.offsetHeight / 2);
    box._sel = null;
  }

  if(!shown){
    box.appendChild(el('div', 'none', DBC.loaded
      ? 'No signal matches that.'
      : 'There is no frame map on the card, so there are no named signals to '
        + 'choose from. Add a DBC file and restart the logger.'));
  }
}

/* Picking a signal fills in everything the frame map already knows and
   suggests a shape - the difference between "choose a signal" and "answer six
   questions about a signal". Anything changed by hand is left alone. */
function chooseSignal(ref, s){
  edCfg.sig = ref;
  if(!edPicked) edCfg.w = guessWidget(ref, s);

  var lo = s.r ? s.lo : s.blo, hi = s.r ? s.hi : s.bhi;
  if(!isFinite(lo) || !isFinite(hi) || hi - lo > 1e7){ lo = 0; hi = 100; }
  edCfg.lo = lo;
  edCfg.hi = hi;
  edCfg.unit = s.u || '';
  edCfg.dec = isFinite(s.d) ? Math.min(s.d, 3) : null;
  if(!edCfg.label) edCfg.label = prettyName(ref);

  fieldsFromCfg();
  renderWidgetPicker();
  renderSignalList(q('sfilter').value);
  refreshPreview();
}

/* Which of the detail fields the chosen drawing actually reads. A state pill
   takes its text and its colour from the frame map's own VAL_ names - it never
   looks at a minimum, a maximum, a decimal count or a threshold - so offering
   those is offering six answers that change nothing. */
var WFIELDS = {
  /*          unit  dec   lo/hi  thresholds */
  state:    [ 0,    0,    0,     0 ],
  number:   [ 1,    1,    0,     1 ],
  compass:  [ 1,    1,    0,     1 ],
  spark:    [ 1,    1,    1,     1 ]
};
function applyFieldVisibility(){
  var f = WFIELDS[edCfg.w] || [1, 1, 1, 1];
  q('fw_unit').hidden   = !f[0];
  q('fw_dec').hidden    = !f[1];
  q('fw_lo').hidden     = !f[2];
  q('fw_hi').hidden     = !f[2];
  q('h_thresh').hidden  = !f[3];
  q('fw_thresh').hidden = !f[3];
  q('fw_lowbad').hidden = !f[3];

  var note = q('statenote');
  if(edCfg.w !== 'state'){ note.hidden = true; return; }
  var sg = findSig(edCfg.sig);
  note.hidden = false;
  note.innerHTML = (sg && sg.v && sg.v.length)
    ? 'The frame map names these states: <b>' + sg.v.join('</b> · <b>')
      + '</b>. They are shown as written, and coloured by what they say &mdash; '
      + 'anything reading fault, alarm or error goes red, ok or ready goes '
      + 'green. There is nothing to scale.'
    : 'This signal has no <code>VAL_</code> names in the frame map, so the '
      + 'number itself is shown. Adding a <code>VAL_</code> line to the '
      + '<code>.dbc</code> is what turns it into words.';
}

function fieldsFromCfg(){
  applyFieldVisibility();
  q('f_label').value = edCfg.label || '';
  q('f_unit').value  = edCfg.unit || '';
  q('f_dec').value   = (edCfg.dec === null || edCfg.dec === undefined) ? '' : edCfg.dec;
  q('f_lo').value    = edCfg.lo;
  q('f_hi').value    = edCfg.hi;
  q('f_warn').value  = (edCfg.warn === null || edCfg.warn === undefined) ? '' : edCfg.warn;
  q('f_crit').value  = (edCfg.crit === null || edCfg.crit === undefined) ? '' : edCfg.crit;
  q('f_lowbad').checked = !!edCfg.lowbad;
}
function cfgFromFields(){
  function opt(id){
    var v = q(id).value.trim();
    return v === '' ? null : parseFloat(v);
  }
  edCfg.label = q('f_label').value;
  edCfg.unit  = q('f_unit').value;
  var dv = q('f_dec').value.trim();
  edCfg.dec   = dv === '' ? null : Math.max(0, Math.min(6, parseInt(dv, 10) || 0));
  edCfg.lo    = parseFloat(q('f_lo').value) || 0;
  edCfg.hi    = parseFloat(q('f_hi').value);
  if(!isFinite(edCfg.hi)) edCfg.hi = edCfg.lo + 100;
  edCfg.warn   = opt('f_warn');
  edCfg.crit   = opt('f_crit');
  edCfg.lowbad = q('f_lowbad').checked ? 1 : 0;
}

/* The preview is the real widget fed the real value. Seeing the needle sit
   where it will sit is worth more than any description of a gauge. */
function refreshPreview(){
  var host = q('prevcell');
  host.innerHTML = '';
  host.className = 'cell';

  host.appendChild(el('div', 'cname', cellTitle(edCfg) || 'no signal chosen'));
  var w = makeWidget(edCfg);
  var gfx = el('div', 'gfx');
  if(w.node) gfx.appendChild(w.node);
  host.appendChild(gfx);

  var raw = LIVE[(edCfg.b || 1) + ':' + edCfg.sig];
  var v = (raw === undefined || raw === '') ? NaN : parseFloat(raw);
  /* With nothing live, park the needle where it can be seen rather than hard
     against the stop. */
  if(!isFinite(v) && edCfg.w !== 'state') v = edCfg.lo + (edCfg.hi - edCfg.lo) * 0.62;
  var z = zoneOf(edCfg, v);

  if(edCfg.w !== 'state'){
    host.appendChild(el('div', 'cval' + (w.node ? '' : ' big') + ' v-' + z,
                        fmtVal(v, decOf(edCfg))));
    host.appendChild(el('div', 'cunit', edCfg.unit || ''));
  }
  if(w.set) w.set(v, (raw === undefined ? String(Math.round(v)) : raw), z);
}

function openEditor(slot){
  var have = CFG.cells[slot];
  /* An existing cell opens on ITS bus; a new one opens on whichever bus the
     operator was last looking at, which is almost always the one they mean. */
  var bus = have ? (have.b || 1) : BUS;

  loadDbc(bus).then(function(){
    edSlot = slot;
    edPicked = !!have;
    edCfg = have ? JSON.parse(JSON.stringify(have))
                 : {w:'number', sig:'', b:bus, label:'', unit:'', lo:0, hi:100,
                    dec:null, warn:null, crit:null, lowbad:0};
    if(!edCfg.b) edCfg.b = bus;

    q('sheettitle').textContent = have ? 'Edit this cell' : 'Add a value';
    q('e_del').style.display = have ? '' : 'none';
    q('sfilter').value = '';
    renderBusPicker();
    renderSignalList('');
    renderWidgetPicker();
    fieldsFromCfg();
    refreshPreview();
    q('sheet').classList.add('on');
  });
}

/* Which bus this cell reads from. Offered as a pair of buttons above the
   signal list rather than buried in the fields, because changing it changes
   what the list below can even offer - and a signal chosen from the wrong
   bus's map is a cell that will never show a value. */
function renderBusPicker(){
  var box = q('ebus');
  if(!box) return;
  box.innerHTML = '';
  for(var i = 1; i <= NBUS; i++){
    (function(n){
      var b = el('button', 'bussel' + (edCfg.b === n ? ' on' : ''), 'CAN ' + n);
      b.onclick = function(){
        if(edCfg.b === n) return;
        edCfg.b = n;
        /* The old signal belonged to the old map. Clearing it is the honest
           move: silently keeping a reference this bus cannot resolve would
           produce a cell that looks configured and never updates. */
        edCfg.sig = '';
        edPicked = false;
        useDbc(n, function(){
          renderBusPicker();
          q('sfilter').value = '';
          renderSignalList('');
          fieldsFromCfg();
          refreshPreview();
        });
      };
      box.appendChild(b);
    })(i);
  }
}
function closeEditor(){ q('sheet').classList.remove('on'); }

/* ==========================================================================
 *  Transmit
 * ======================================================================== */
/* "620:620 mm|690:690 mm" -> [{v:620, l:'620 mm'}, ...]. Written by whoever set
   the value up; the logger only stores the string. */
function parseChoices(str){
  return String(str || '').split('|').filter(Boolean).map(function(p){
    var i = p.indexOf(':');
    var v = parseFloat(i < 0 ? p : p.slice(0, i));
    return {v: isFinite(v) ? v : 0, l: (i < 0 ? p : p.slice(i + 1)) || String(v)};
  });
}
function dumpChoices(list){
  return list.map(function(c){ return trimNum(c.v) + ':' + c.l; }).join('|');
}

function paintArm(){
  var card = q('armcard');
  card.classList.toggle('on', ARMED);
  q('armstate').textContent = ARMED ? 'ARMED' : 'NOT ARMED';
  q('armbtn').textContent = ARMED ? 'DISARM' : 'ARM TRANSMIT';
  q('armsub').textContent = ARMED
    ? 'Disarms itself in ' + hms(ARMLEFT) + ' unless something is sent'
    : (CANTX ? 'Every Send button is disabled until you arm'
             : 'This build is listen-only — it cannot write to the bus at all');
  q('armfill').style.width =
    Math.max(0, Math.min(100, (ARMLEFT / 300) * 100)).toFixed(1) + '%';

  /* The pinned copy says the same thing in less room. */
  var st = q('armstick');
  st.classList.toggle('live', ARMED);
  q('stickstate').textContent = ARMED ? 'ARMED' : 'NOT ARMED';
  q('stickbtn').textContent   = ARMED ? 'DISARM' : 'ARM TRANSMIT';
  q('sticksub').textContent   = ARMED ? 'disarms in ' + hms(ARMLEFT) : '';
  if(TAB !== 'send') st.classList.remove('on');
}

function txRange(t){
  var dp = (t.dec === null || t.dec === undefined) ? 2 : t.dec;
  if(t.raw) return t.id + ' · ' + (t.data || 'no bytes');
  var s = sigName(t.sig);
  if(t.style === 'choice' || t.style === 'toggle' || t.style === 'enum') return s;
  return s + ' · ' + t.lo.toFixed(dp) + ' to ' + t.hi.toFixed(dp) +
         (t.unit ? ' ' + t.unit : '');
}

/* The input a value is picked with. This is the part worth getting right: a
   tyre size is not a number somebody should be typing next to a running
   machine, it is one of the four sizes the fleet uses. */
/* What is currently in each Send input, kept across re-draws.
 *
 * The Send tab is rebuilt whenever anything about the logger changes - arming,
 * a poll, a frame arriving - and every rebuild used to put the inputs back to
 * the values they were set up with, throwing away whatever had been typed. It
 * also meant that after sending a frame the boxes forgot what had just gone
 * out, which for a multiplexed frame is the one thing worth remembering: the
 * whole frame is written every time, so the values you did not touch are as
 * much a part of the command as the one you did.
 *
 * So a value that has been typed or sent stays put. It is kept in the page and
 * nowhere else: reloading gives a clean slate, and so does the Reset on each
 * frame. Nothing is written to the logger by remembering it. */
var TXVAL = {};

function txCur(t, i){
  var v = TXVAL[i];
  return (v === undefined || !isFinite(v)) ? t.preset : v;
}

/* The input a value is picked with. This is the part worth getting right: a
   tyre size is not a number somebody should be typing next to a running
   machine, it is one of the four sizes the fleet uses. */
function buildInput(t, i){
  var wrap = el('div', 'inp');
  var cur = txCur(t, i);
  function keep(v){ var n = parseFloat(v); if(isFinite(n)) TXVAL[i] = n; }

  function options(list){
    var sel = el('select');
    sel.dataset.role = 'value';
    list.forEach(function(o){
      var e2 = el('option', null, o.l);
      e2.value = o.v;
      if(Math.abs(o.v - cur) < 1e-9) e2.selected = true;
      sel.appendChild(e2);
    });
    sel.onchange = function(){ keep(sel.value); };
    wrap.appendChild(sel);
    return wrap;
  }

  if(t.style === 'enum'){
    var s = findSig(t.sig);
    var labels = (s && s.v && s.v.length) ? s.v : null;
    if(labels){
      return options(labels.map(function(l, k){ return {v:k, l:l}; }));
    }
    /* The frame map has no labels for this signal after all - fall through to
       a plain number rather than showing an empty list. */
  } else if(t.style === 'choice'){
    var list = parseChoices(t.choices);
    if(list.length) return options(list);
  } else if(t.style === 'toggle'){
    var two = parseChoices(t.choices);
    if(two.length < 2) two = [{v:0, l:'Off'}, {v:1, l:'On'}];
    var seg = el('div', 'seg');
    var hidden = el('input');
    hidden.type = 'hidden';
    hidden.dataset.role = 'value';
    hidden.value = cur;
    two.slice(0, 2).forEach(function(o){
      var b = el('button', Math.abs(o.v - cur) < 1e-9 ? 'on' : '', o.l);
      b.dataset.opt = o.v;
      b.onclick = function(){
        hidden.value = o.v;
        keep(o.v);
        Array.prototype.forEach.call(seg.children, function(x){
          x.classList.toggle('on', x === b);
        });
      };
      seg.appendChild(b);
    });
    wrap.appendChild(seg);
    wrap.appendChild(hidden);
    return wrap;
  } else if(t.style === 'slider'){
    var rng = el('input');
    rng.type = 'range';
    rng.min = t.lo; rng.max = t.hi;
    rng.step = t.step || 'any';
    rng.value = cur;
    rng.dataset.role = 'value';
    var out = el('div', 'rv', fmtVal(cur, t.dec === null ? 2 : t.dec) +
                              (t.unit ? ' ' + t.unit : ''));
    rng.oninput = function(){
      keep(rng.value);
      out.textContent = fmtVal(parseFloat(rng.value),
                               t.dec === null ? 2 : t.dec) +
                        (t.unit ? ' ' + t.unit : '');
    };
    wrap.appendChild(rng);
    wrap.appendChild(out);
    return wrap;
  }

  var inp = el('input');
  inp.type = 'number';
  inp.step = t.step || 'any';
  inp.min = t.lo; inp.max = t.hi;
  inp.value = cur;
  inp.dataset.role = 'value';
  inp.oninput = function(){ keep(inp.value); };

  function nudge(by){
    var st = parseFloat(t.step);
    if(!isFinite(st) || st <= 0) st = 1;
    var v = parseFloat(inp.value);
    if(!isFinite(v)) v = t.lo;
    v += by * st;
    if(v < t.lo) v = t.lo;
    if(v > t.hi) v = t.hi;
    /* Adding 0.1 ten times is 0.9999999999999999. Rounded, so the box shows the
       number that was asked for rather than the one binary floats reached. */
    inp.value = parseFloat(v.toFixed(6));
    keep(inp.value);
  }

  var stepper = el('div', 'stepper');
  ['\u2212', '+'].forEach(function(glyph, k){
    var b = el('button', null, glyph);
    b.dataset.nudge = k ? '1' : '-1';   /* not a Send: see paintSendState() */
    b.title = (k ? 'Up' : 'Down') + ' one step of '
            + trimNum(parseFloat(t.step) || 1) + (t.unit ? ' ' + t.unit : '');
    b.onclick = function(){ nudge(k ? 1 : -1); };
    if(k) stepper.appendChild(b); else { stepper.appendChild(b);
                                         stepper.appendChild(inp); }
  });
  wrap.appendChild(stepper);
  wrap.appendChild(el('div', 'u', t.unit || ''));
  return wrap;
}

function renderSend(){
  var box = q('sendlist');
  box.innerHTML = '';
  var keys = Object.keys(CFG.tx).map(Number).sort(function(a,b){return a-b;});

  /* With nothing set up, the whole card stays away. A fresh logger's Send tab
     is the arm button and the one-off frame, and nothing else. */
  q('savedcard').hidden = keys.length === 0;

  /* One frame, one Send button. Which values share a frame is txUnits()' answer
     and nobody else's - the editor boxes them by exactly the same call, so the
     two tabs cannot say different things about the same set of values. */
  function valueRow(i, withSend){
    var t = CFG.tx[i];
    var row = el('div', 'sendrow');
    row.dataset.cmd = i;

    var lbl = el('div', 'lbl', t.label);
    var sub = el('small', null, txRange(t));
    /* Only on a row that stands alone. Inside a frame's box the header has
       already said which code the whole box goes out under. */
    var mn = withSend ? muxNote(t.sig) : '';
    if(mn) sub.appendChild(el('em', null, ' · ' + mn));
    lbl.appendChild(sub);
    row.appendChild(lbl);

    if(!t.raw) row.appendChild(buildInput(t, i));

    if(withSend){
      var send = el('button', null, 'Send');
      send.dataset.role = 'send';
      row.appendChild(send);

      if(t.cyclic){
        var cyc = el('button', 'cyc', 'Repeat');
        cyc.dataset.role = 'cyc';
        cyc.title = 'Keep sending this every ' + t.cyclic + ' ms';
        row.appendChild(cyc);
      }
    }
    return row;
  }

  /* One frame's box: its rows, one Send, and a Reset for what has been typed
     into it. A single-signal frame standing on its own is a bare row - a box
     around one thing says nothing. */
  function unitBox(u, titled){
    if(u.ids.length < 2 && !titled) return valueRow(u.ids[0], true);

    var wrap = el('div', 'sendgroup');
    wrap.dataset.ids = u.ids.join(',');
    var head = el('div', 'ghead');
    head.appendChild(el('b', null, titled ? txUnitTitle(CFG.tx, u) : u.msg));
    head.appendChild(el('span', null, txUnitNote(CFG.tx, u)));
    wrap.appendChild(head);
    u.ids.forEach(function(i){ wrap.appendChild(valueRow(i, false)); });

    var acts = el('div', 'gacts');
    var send = el('button', 'pri',
                  u.ids.length > 1 ? 'Send all ' + u.ids.length : 'Send');
    send.dataset.role = 'sendunit';
    acts.appendChild(send);

    if(u.ids.length === 1 && CFG.tx[u.ids[0]].cyclic){
      var cyc = el('button', 'cyc', 'Repeat');
      cyc.dataset.role = 'cycunit';
      acts.appendChild(cyc);
    }

    var rst = el('button', 'quiet', 'Reset');
    rst.dataset.role = 'reset';
    rst.title = 'Put these inputs back to the values they were set up with';
    acts.appendChild(rst);

    wrap.appendChild(acts);
    return wrap;
  }

  /* A message that holds several frames is drawn as one outer box with its
     frames inside it, so ABS_Cmd reads as one message carrying six commands
     rather than six unrelated things that share a name by accident. */
  txFrames(CFG.tx).forEach(function(fr){
    if(fr.units.length < 2){ box.appendChild(unitBox(fr.units[0], false)); return; }

    var outer = el('div', 'sendgroup msgbox');
    var oh = el('div', 'ghead');
    oh.appendChild(el('b', null, fr.msg));
    oh.appendChild(el('span', null, 'multiplexed — ' + fr.units.length
      + ' frames on one identifier, each sent and removed on its own'));
    outer.appendChild(oh);
    fr.units.forEach(function(u){ outer.appendChild(unitBox(u, true)); });
    box.appendChild(outer);
  });

  q('sendnote').textContent = 'Values are written to the bus and appear in the '
    + 'recording with a TX: prefix on the message name.';
  paintSendState();
}

/* "Message.Signal" -> "Message" */
function msgOf(ref){
  var dot = String(ref || '').indexOf('.');
  return dot < 0 ? String(ref || '') : ref.slice(0, dot);
}

/* THE UNIT IS THE FRAME.

   What leaves the logger is a frame. For a multiplexed message a frame is the
   message AND one selector code; for anything else it is the message. The
   values of a frame are added, removed and sent together, under one button,
   because a frame's bytes all go out whether or not somebody typed them.

   A message is MULTIPLEXED when the .dbc marks it - an M selector and m<code>
   payloads - or when the setup file says so, which is the manual override for
   a file that multiplexes in fact and does not admit it. Nothing is inferred
   from the bit layout: a guess here writes a real command to a real ECU.

   So one message can hold several frames. ABS_Cmd holds six, one per opcode,
   and they are six separate things to send and to delete. Diagnostics holds
   two, each with two signals in it.

   Both tabs ask these functions and nobody else, so a box in the editor and a
   Send button on the Send tab cannot mean different things. */

/* The selector of a message: the file's own M signal, else the one the setup
   named by hand. '' when the message is not multiplexed at all. */
function muxSelectorOf(name, map){
  var out = '';
  DBC.m.forEach(function(m){
    if(m.n !== name) return;
    m.s.forEach(function(sg){ if(sg.mx === -2) out = sg.n; });
  });
  if(out || !map) return out;
  Object.keys(map).forEach(function(k){
    var t = map[k];
    if(t && t.sig && t.msel && msgOf(t.sig) === name) out = t.msel;
  });
  return out;
}

/* The selector code this value travels under: the file's own m<code>, else the
   code the override gave it. null when its message is not multiplexed, which
   is what makes the whole message one frame. */
function muxCodeOf(t){
  if(!t || !t.sig) return null;
  var ref = t.sig, mn = msgOf(ref), code = null;
  DBC.m.forEach(function(m){
    if(m.n !== mn || !m.mux) return;
    m.s.forEach(function(sg){
      if(m.n + '.' + sg.n === ref && sg.mx >= 0) code = sg.mx;
    });
  });
  if(code !== null) return code;
  /* The override. Read even with no frame map loaded, which is the case the
     values carry it for: opening the page before a .dbc reaches the card. */
  if(t.msel && t.mxc !== null && t.mxc !== undefined && isFinite(t.mxc)) {
    return +t.mxc;
  }
  return null;
}

/* One frame, one unit. A one-off raw frame names no message and is only ever
   itself. */
function txUnitKey(map, i){
  var t = map[i];
  if(!t || !t.sig) return 'i' + i;
  var c = muxCodeOf(t);
  /* Keyed by BUS as well. Two buses routinely carry a message of the same
     name, and grouping them together would build one frame out of values
     belonging to two different wires - which cannot be sent at all.
     '#' cannot occur in a DBC name, so one message's code can never
     collide with another message that happens to be named after it. */
  return 'b' + (t.b || 1) + 'm' + msgOf(t.sig) + (c === null ? '' : '#' + c);
}

/* [{key, ids, msg, code, mux}], in the order the values were set up. */
function txUnits(map){
  var order = [], at = {};
  Object.keys(map).map(Number).sort(function(a, b){ return a - b; })
    .forEach(function(i){
      var t = map[i];
      if(!t || !t.label) return;
      var k = txUnitKey(map, i);
      if(at[k] === undefined){ at[k] = order.length; order.push({key:k, ids:[]}); }
      order[at[k]].ids.push(i);
    });
  order.forEach(function(u){
    var t = map[u.ids[0]];
    u.msg  = (t && t.sig) ? msgOf(t.sig) : '';
    u.bus  = (t && t.b) ? t.b : 1;
    u.code = muxCodeOf(t);
    u.mux  = u.code !== null;
  });
  return order;
}

/* The same units, gathered under the message they came from. A multiplexed
   message holding several codes is drawn as one outer box with a frame inside
   it per code, so the page never suggests that ABS_Cmd is one thing to send
   when it is six. */
function txFrames(map){
  var out = [], at = {};
  txUnits(map).forEach(function(u){
    var k = 'b' + u.bus + (u.msg || u.key);
    if(at[k] === undefined){
      at[k] = out.length;
      out.push({msg:u.msg, bus:u.bus, units:[]});
    }
    out[at[k]].units.push(u);
  });
  return out;
}

/* What one frame calls itself: the message, and the selector code when the
   message holds more than one. */
function txUnitTitle(map, u){
  if(u.code === null) return u.msg;
  var sel = muxSelectorOf(u.msg, map);
  return (sel ? sel : 'code') + ' = ' + u.code;
}

/* What the box says about itself. */
function txUnitNote(map, u){
  var n = u.ids.length;
  if(n > 1) return n + ' signals are one frame: added, sent and removed together';
  /* With one signal in it there is nothing to explain that the title has not
     already said - and a box captioned "sent with Command = 16" under a title
     reading "Command = 16" is noise. */
  return u.code === null ? 'one signal, one frame' : '';
}

/* A signal that only exists under one multiplexor code cannot be written
   without that code. The logger writes it automatically; this says so, because
   a value silently gaining a companion is exactly the kind of thing somebody
   needs to be told once. */
function muxNote(ref){
  if(!ref || !DBC.m.length) return '';
  var mn = msgOf(ref), out = '';
  DBC.m.forEach(function(m){
    if(m.n !== mn) return;
    var target = null, sel = null;
    m.s.forEach(function(s){
      if(m.n + '.' + s.n === ref) target = s;
      if(s.mx === -2) sel = s;
    });
    if(target && sel && target.mx >= 0){
      out = 'sent with ' + sel.n + ' = ' + target.mx;
    }
  });
  return out;
}

function paintSendState(){
  var live = ARMED && CANTX;
  Array.prototype.forEach.call(q('sendlist').querySelectorAll('button'),
    function(b){
      if(b.dataset.opt !== undefined) return;      /* a two-state choice */
      /* Reset only puts the inputs back to what they were set up with. It
         writes nothing to the bus, so arming has no say over it. */
      b.disabled = (b.dataset.role === 'reset' ||
                    b.dataset.nudge !== undefined) ? false : !live;
      if(b.dataset.role === 'cyc' || b.dataset.role === 'cycunit'){
        var host = b.closest('.sendrow');
        var idx  = host ? +host.dataset.cmd
                        : +b.closest('.sendgroup').dataset.ids.split(',')[0];
        var on = !!(CYC & (1 << idx));
        b.classList.toggle('on', on);
        b.textContent = on ? 'Repeating' : 'Repeat';
      }
    });
  q('rawsend').disabled = !live;
}

/* Reads whatever input a row is carrying, whichever of the five kinds it is. */
function rowValue(row){
  var inp = row.querySelector('[data-role=value]');
  var v = inp ? parseFloat(inp.value) : 0;
  return isFinite(v) ? v : 0;
}

q('sendlist').addEventListener('click', function(e){
  var b = e.target.closest('button');
  if(!b || b.disabled || b.dataset.opt !== undefined) return;
  if(b.dataset.nudge !== undefined) return;   /* a stepper, handled on itself */

  /* A frame's own box. Everything in it is one frame - one message under one
     selector code - so it is one request, and the logger writes every one of
     those signals into the eight bytes that go out. That is the whole reason
     they share a button: the bytes leave together whether or not somebody
     typed them, so the page refuses to pretend one of them can be sent by
     itself. */
  if(b.dataset.role === 'sendunit' || b.dataset.role === 'reset'){
    var wrap = b.closest('.sendgroup');
    var ids = wrap.dataset.ids.split(',');

    if(b.dataset.role === 'reset'){
      ids.forEach(function(i){ delete TXVAL[+i]; });
      renderSend();
      return;
    }

    var vals = ids.map(function(i){
      var v = rowValue(wrap.querySelector('.sendrow[data-cmd="' + i + '"]'));
      TXVAL[+i] = v;
      return v;
    });

    /* Out of range is refused here rather than clamped on the logger, because
       a command silently changed on the way out is worse than one refused. */
    var bad = null;
    ids.forEach(function(i, k){
      var t2 = CFG.tx[+i];
      if(bad || !t2 || t2.raw) return;
      if(t2.style === 'choice' || t2.style === 'enum' || t2.style === 'toggle') return;
      if(!isFinite(vals[k]) || vals[k] < t2.lo || vals[k] > t2.hi) bad = t2;
    });
    if(bad){
      toast('Not sent', bad.label + ' must be between ' + bad.lo + ' and '
            + bad.hi, 'bad');
      return;
    }

    postForm('/api/tx/send', {cmds:ids.join(','), values:vals.join(',')})
      .then(pollDash);
    return;
  }

  if(b.dataset.role === 'cycunit'){
    var w2 = b.closest('.sendgroup');
    var only = +w2.dataset.ids.split(',')[0];
    var cv = rowValue(w2.querySelector('.sendrow[data-cmd="' + only + '"]'));
    TXVAL[only] = cv;
    postForm('/api/tx/cyclic', {cmd:only, on:(CYC & (1 << only)) ? 0 : 1,
                                value:cv}).then(pollDash);
    return;
  }

  var row = b.closest('.sendrow');
  var i = +row.dataset.cmd, t = CFG.tx[i];
  var inp = row.querySelector('[data-role=value]');
  var v = inp ? parseFloat(inp.value) : 0;
  if(isFinite(v)) TXVAL[i] = v;

  if(b.dataset.role === 'send'){
    if(!t.raw && t.style !== 'choice' && t.style !== 'enum' &&
       t.style !== 'toggle' && (!isFinite(v) || v < t.lo || v > t.hi)){
      toast('Not sent', 'The value must be between ' + t.lo + ' and ' + t.hi, 'bad');
      return;
    }
    postForm('/api/tx/send', {cmd:i, value:isFinite(v) ? v : 0}).then(pollDash);
  } else if(b.dataset.role === 'cyc'){
    postForm('/api/tx/cyclic', {cmd:i, on:(CYC & (1 << i)) ? 0 : 1,
                                value:isFinite(v) ? v : 0}).then(pollDash);
  }
});

/* ---- setting the sendable values up ------------------------------------ */
var TXED = {};

/* THE MANUAL OVERRIDE.
 *
 * A .dbc can be multiplexed in fact and not say so: payload signals sitting on
 * the same bits, an opcode byte in front of them, and no M or m<code> marker
 * anywhere in the file. The old ABS map is exactly that. Nothing in the file
 * can be read to infer it - overlapping bits are a hint a person can follow,
 * not a declaration - and guessing here writes a real command to a real ECU,
 * so the page asks instead.
 *
 * Two things are needed and neither can be skipped: WHICH signal is the
 * selector, and WHICH CODE each of the others travels under. A selector on its
 * own is useless - knowing that Cmd_Op selects does not say that Cmd_Amp means
 * opcode 16 - so the codes are asked for one signal at a time.
 *
 * The right fix is still to put the markers in the .dbc. This is for the file
 * you have rather than the file you want. */
function overrideOffered(map, fr){
  if(!fr.msg || isMuxMsg(fr.msg)) return false;      /* the file already said */
  var n = 0;
  Object.keys(map).forEach(function(k){
    var t = map[k];
    if(t && t.sig && msgOf(t.sig) === fr.msg) n++;
  });
  return n > 1 || overrideSelector(map, fr.msg) !== '';
}

function overrideSelector(map, msg){
  var out = '';
  Object.keys(map).forEach(function(k){
    var t = map[k];
    if(t && t.sig && t.msel && msgOf(t.sig) === msg) out = t.msel;
  });
  return out;
}

/* Turning it on removes the selector's own value: the logger writes it from
   the code of whatever payload is being sent, which is the only way it can be
   right every time - exactly as it does for a declared M. */
function overrideOn(msg, sel){
  Object.keys(TXED).forEach(function(k){
    var t = TXED[k];
    if(!t || !t.sig || msgOf(t.sig) !== msg) return;
    if(sigName(t.sig) === sel){ delete TXED[k]; return; }
    t.msel = sel;
    if(t.mxc === null || t.mxc === undefined || !isFinite(t.mxc)) t.mxc = 0;
  });
}

function overrideOff(msg){
  Object.keys(TXED).forEach(function(k){
    var t = TXED[k];
    if(!t || !t.sig || msgOf(t.sig) !== msg) return;
    t.msel = ''; t.mxc = null;
  });
  /* The frame is a plain message again, so it has to be whole again - the
     signal that was acting as the selector comes back as a value. */
  DBC.m.forEach(function(m){ if(m.n === msg) fillFromMessage(m); });
}

/* The control on the message's own header. */
function muxOverrideControl(map, fr){
  if(!overrideOffered(map, fr)) return null;
  var cur = overrideSelector(map, fr.msg);

  var wrap = el('div', 'muxctl');
  if(!cur){
    /* A picker rather than a switch, because there is no sensible default: the
       selector is a fact about the ECU that only the person in front of it
       knows. Choosing one is what turns the override on. */
    var sel = el('select');
    sel.title = 'Say the message is multiplexed when the frame map does not, '
              + 'by naming the signal that selects the payload';
    var none = el('option', null, 'not multiplexed');
    none.value = '';
    sel.appendChild(none);
    frameSignalNames(map, fr.msg).forEach(function(n){
      var o = el('option', null, n + ' selects');
      o.value = n;
      sel.appendChild(o);
    });
    sel.onchange = function(){
      if(!sel.value) return;
      overrideOn(fr.msg, sel.value);
      renderTxEdit();
      toast('Multiplexed by hand', fr.msg + ' now sends ' + sel.value
            + ' with every frame — give each value the code it belongs to',
            'ok');
    };
    wrap.appendChild(sel);
    return wrap;
  }

  wrap.appendChild(el('span', 'sub', 'selector ' + cur + ' — set by hand'));
  var off = el('button', null, 'Not multiplexed');
  off.onclick = function(){ overrideOff(fr.msg); renderTxEdit(); };
  wrap.appendChild(off);
  return wrap;
}

/* Every signal the message could offer as a selector: what is set up, plus
   what the frame map knows, so a signal that is only ever the selector can be
   chosen without first being added as a value. */
function frameSignalNames(map, msg){
  var seen = {}, out = [];
  Object.keys(map).forEach(function(k){
    var t = map[k];
    if(t && t.sig && msgOf(t.sig) === msg && !seen[sigName(t.sig)]){
      seen[sigName(t.sig)] = 1; out.push(sigName(t.sig));
    }
  });
  DBC.m.forEach(function(m){
    if(m.n !== msg) return;
    m.s.forEach(function(s){ if(!seen[s.n]){ seen[s.n] = 1; out.push(s.n); } });
  });
  return out;
}

function renderTxEdit(){
  var box = q('txeditlist');
  box.innerHTML = '';
  var keys = Object.keys(TXED).map(Number).sort(function(a,b){return a-b;});

  if(!keys.length){
    box.appendChild(el('div', 'hint',
      'Nothing set up yet. Press "Add a value" below.'));
  }

  /* Boxed by exactly the call the Send tab uses, because a box here and a Send
     button there have to mean the same thing. The unit is the frame: one
     message, and one selector code when the message is multiplexed. A message
     holding several codes gets an outer box around its frames. */
  var wraps = {}, unitOf = {};
  var frames = txFrames(TXED);
  frames.forEach(function(fr){
    fr.units.forEach(function(u){
      u.frame = fr;
      u.ids.forEach(function(k){ unitOf[k] = u; });
    });
  });

  /* The outer box for a message that holds more than one frame, and the
     manual-override control, which belongs to the message rather than to any
     one frame inside it. */
  /* An outer box only where there is genuinely something to contain: a message
     holding more than one frame. With one frame the message and the frame are
     the same thing, and drawing both would print the name twice - so the
     override control goes on that frame's own header instead. */
  var outers = {};
  function outerFor(fr){
    if(outers[fr.msg] !== undefined) return outers[fr.msg];
    if(fr.units.length < 2) return (outers[fr.msg] = null);
    var o = el('div', 'sendgroup msgbox');
    var oh = el('div', 'ghead');
    oh.appendChild(el('b', null, fr.msg));
    oh.appendChild(el('span', null, 'multiplexed — ' + fr.units.length
      + ' frames on one identifier'
      + (fr.bus > 1 ? ' · CAN ' + fr.bus : '')));
    var ctl = muxOverrideControl(TXED, fr);
    if(ctl) oh.appendChild(ctl);
    o.appendChild(oh);
    box.appendChild(o);
    return (outers[fr.msg] = o);
  }

  keys.forEach(function(i){
    var t = TXED[i];
    var card = el('div', 'txcard');

    var u     = unitOf[i];
    var unit  = u ? u.ids : null;
    var host  = u ? (outerFor(u.frame) || box) : box;

    /* The frame's own box, built once for the first value in it. Everything in
       it goes out in the same eight bytes, so it is removed as one thing: take
       one signal out and the frame still goes out, carrying that signal as
       whatever happens to be in those bits. */
    if(unit && !wraps[u.key]){
      var wrap = el('div', 'sendgroup txgroup');
      var gh = el('div', 'ghead');
      gh.appendChild(el('b', null, u.frame.units.length > 1
        ? txUnitTitle(TXED, u) : u.msg));
      gh.appendChild(el('span', null, txUnitNote(TXED, u)));

      var gdel = el('button', null, unit.length > 1
        ? 'Remove all ' + unit.length : 'Remove');
      gdel.onclick = function(){
        unit.forEach(function(k){ delete TXED[k]; });
        renderTxEdit();
      };
      gh.appendChild(gdel);
      /* With no outer box there is nowhere else for it to live. */
      if(u.frame.units.length < 2){
        var ctl2 = muxOverrideControl(TXED, u.frame);
        if(ctl2) gh.appendChild(ctl2);
      }
      wrap.appendChild(gh);
      host.appendChild(wrap);
      wraps[u.key] = wrap;
    }

    var head = el('div', 'head');
    head.appendChild(el('b', null, t.label || 'Untitled value'));

    /* A Remove of its own only for a raw frame, which is only ever itself.
       Everything else is removed with its frame, on the box above. */
    if(!unit){
      var del = el('button', null, 'Remove');
      del.onclick = function(){
        delete TXED[i];
        renderTxEdit();
      };
      head.appendChild(del);
    }
    card.appendChild(head);

    var f = el('div', 'fields');
    function field(lbl, key, type, span, attrs){
      var box = el('div');
      if(span) box.style.gridColumn = 'span ' + span;
      var id = 'txf_' + key + '_' + i;
      var l = el('label', null, lbl); l.setAttribute('for', id);
      box.appendChild(l);
      var inp = el('input');
      inp.id = id;
      inp.type = type || 'text';
      if(attrs) Object.keys(attrs).forEach(function(k){ inp[k] = attrs[k]; });
      inp.value = (t[key] === null || t[key] === undefined) ? '' : t[key];
      inp.oninput = function(){
        t[key] = (type === 'number') ? parseFloat(inp.value) : inp.value;
        if(key === 'label') head.firstChild.textContent = inp.value || 'Untitled value';
      };
      box.appendChild(inp);
      f.appendChild(box);
      return inp;
    }
    function select(lbl, id, list, cur, onch, span){
      var box = el('div');
      if(span) box.style.gridColumn = 'span ' + span;
      var l = el('label', null, lbl); l.setAttribute('for', id);
      box.appendChild(l);
      var sel = el('select');
      sel.id = id;
      list.forEach(function(o){
        var e2 = el('option', null, o.l);
        e2.value = o.v;
        if(o.v === cur) e2.selected = true;
        sel.appendChild(e2);
      });
      sel.onchange = function(){ onch(sel.value); };
      box.appendChild(sel);
      f.appendChild(box);
      return sel;
    }

    field('Name', 'label', 'text', 2);

    /* Only what this logger can actually write. The selector of a multiplexed
       message is not offered - it is written from the code of whatever payload
       is being sent - and neither is a plain signal of a multiplexed message,
       which this build cannot place because it belongs to every code at once
       rather than to any one frame. */
    var sigs = [{v:'', l:'— choose a signal —'}];
    DBC.m.forEach(function(m){
      m.s.forEach(function(s){
        if(m.mux && s.mx === -2) return;
        if(m.mux && s.mx === -1) return;
        sigs.push({v:m.n + '.' + s.n,
                   l:m.n + '.' + s.n + (s.u ? '  (' + s.u + ')' : '')});
      });
    });
    select('Signal', 'txsig' + i, sigs, t.sig, function(v){
      t.sig = v;
      t.raw = false;
      t.msel = ''; t.mxc = null;         /* an override belongs to the old one */
      var s = findSig(v);
      if(s){
        /* The input must stop where the signal does, so the bit limits win
           over the file's annotation whenever they are narrower. */
        t.lo = Math.max(s.r ? s.lo : s.blo, s.blo);
        t.hi = Math.min(s.r ? s.hi : s.bhi, s.bhi);
        t.unit = s.u || '';
        t.dec = isFinite(s.d) ? Math.min(s.d, 3) : null;
        if(!isFinite(t.preset) || t.preset < t.lo || t.preset > t.hi) t.preset = t.lo;
        /* A signal the frame map gives names to is a list, not a number. */
        if(s.v && s.v.length) t.style = 'enum';
        else if(s.b === 1)    t.style = 'toggle';
      }
      /* Choosing a signal by hand brings its whole frame with it, for the same
         reason removing one takes the rest away: the frame's eight bytes go
         out together, so half of it is not a thing anyone can set up. */
      var mn = msgOf(v);
      DBC.m.forEach(function(m2){ if(m2.n === mn) fillFromMessage(m2); });
      renderTxEdit();
    }, 2);

    /* The code this value travels under, when the message was multiplexed by
       hand. Without it the frame would go out under opcode 0 whatever the
       payload, which is a command that looks sent and is not the one asked
       for. Declared multiplexing needs no field - the map already says it. */
    if(t.msel){
      var codes = el('div');
      codes.style.gridColumn = 'span 2';
      var cid = 'txmxc' + i;
      var cl = el('label', null, t.msel + ' is set to');
      cl.setAttribute('for', cid);
      codes.appendChild(cl);
      var ci = el('input');
      ci.id = cid; ci.type = 'number'; ci.min = 0; ci.step = 1;
      ci.value = (t.mxc === null || t.mxc === undefined) ? 0 : t.mxc;
      ci.oninput = function(){ t.mxc = parseInt(ci.value, 10) || 0; };
      ci.onchange = function(){ renderTxEdit(); };
      codes.appendChild(ci);
      codes.appendChild(el('div', 'sub', 'the selector code this value is sent '
        + 'under — values sharing a code share a frame'));
      f.appendChild(codes);
    }

    var sg = findSig(t.sig);
    var styles = [
      {v:'number', l:'Type a number'},
      {v:'slider', l:'Slider'},
      {v:'choice', l:'Pick from a list I write'},
      {v:'toggle', l:'Two states'}
    ];
    if(sg && sg.v && sg.v.length){
      styles.splice(2, 0, {v:'enum', l:'Pick from the frame map’s own names'});
    }
    select('How the value is picked', 'txst' + i, styles, t.style || 'number',
           function(v){ t.style = v; renderTxEdit(); }, 2);

    if(t.style === 'number' || t.style === 'slider'){
      field('Minimum', 'lo', 'number', 0, {step:'any'});
      field('Maximum', 'hi', 'number', 0, {step:'any'});
      field('Step', 'step', 'number', 0, {step:'any'});
      field('Default', 'preset', 'number', 0, {step:'any'});
    } else if(t.style === 'enum'){
      var d2 = el('div');
      d2.style.gridColumn = 'span 2';
      d2.appendChild(el('label', null, 'From the frame map'));
      d2.appendChild(el('div', 'sub',
        sg && sg.v.length ? sg.v.join(' · ') : 'this signal has no names'));
      f.appendChild(d2);
    }

    card.appendChild(f);

    if(t.style === 'choice' || t.style === 'toggle'){
      var lim = (t.style === 'toggle') ? 2 : 8;
      card.appendChild(el('h4', null, t.style === 'toggle'
        ? 'The two states' : 'The list to pick from'));
      var opts = el('div', 'opts');
      var list = parseChoices(t.choices);
      if(!list.length){
        list = (t.style === 'toggle') ? [{v:0, l:'Off'}, {v:1, l:'On'}]
                                      : [{v:t.lo || 0, l:''}];
      }
      function sync(){
        t.choices = dumpChoices(list);
        if(list.length) t.preset = list[0].v;
      }
      list.forEach(function(o, k){
        var r = el('div', 'optrow');
        var vi = el('input');
        vi.type = 'number'; vi.step = 'any'; vi.value = o.v;
        vi.title = 'The value that goes on the bus';
        vi.oninput = function(){ o.v = parseFloat(vi.value) || 0; sync(); };
        var li = el('input');
        li.placeholder = 'What it is called' + (t.unit ? ' (e.g. 690 ' + t.unit + ')' : '');
        li.value = o.l;
        li.oninput = function(){ o.l = li.value.replace(/[|:]/g, ''); sync(); };
        r.appendChild(vi); r.appendChild(li);
        if(t.style === 'choice'){
          var rm = el('button', null, '×');
          rm.onclick = function(){ list.splice(k, 1); sync(); renderTxEdit(); };
          r.appendChild(rm);
        }
        opts.appendChild(r);
      });
      sync();
      card.appendChild(opts);

      if(t.style === 'choice' && list.length < lim){
        var add = el('button', 'reboot', 'Add an option');
        add.onclick = function(){
          list.push({v:list.length ? list[list.length - 1].v : 0, l:''});
          sync();
          renderTxEdit();
        };
        card.appendChild(add);
      }
    }

    var f2 = el('div', 'fields');
    f2.style.marginTop = '10px';
    var rid = 'txcyc' + i;
    var rd = el('div');
    rd.style.gridColumn = 'span 2';
    var rl = el('label', null, 'Repeat every, milliseconds (0 = send once)');
    rl.setAttribute('for', rid);
    rd.appendChild(rl);
    var ri = el('input');
    ri.id = rid; ri.type = 'number'; ri.min = 0; ri.step = 10;
    ri.value = t.cyclic || 0;
    ri.oninput = function(){ t.cyclic = parseInt(ri.value, 10) || 0; };
    rd.appendChild(ri);
    f2.appendChild(rd);


    card.appendChild(f2);

    ((u && wraps[u.key]) || box).appendChild(card);
  });
}

/* What a signal that is being SENT should look like, before anyone says
   otherwise. Same spirit as guessWidget() on the dashboard side: the frame map
   already knows most of it, so nobody should have to retype it. */
function txStyleFor(s, span){
  if(s.v && s.v.length) return 'enum';    /* the file already named the states */
  if(s.b === 1)         return 'toggle';
  /* A slider is only an input if its whole travel is somewhere you might want
     to be. A 32-bit uptime counter declared [0|4294967295] is a number box. */
  if(s.r && span > 0 && span <= 1e5) return 'slider';
  return 'number';
}
/* 1, 2 or 5 times a power of ten - the steps a person reads off a scale. */
function niceStep(x){
  if(!(x > 0)) return 1;
  var p = Math.pow(10, Math.floor(Math.log(x) / Math.LN10));
  var m = x / p;
  return (m <= 1 ? 1 : m <= 2 ? 2 : m <= 5 ? 5 : 10) * p;
}
function txFromSignal(ref, s){
  var lo = Math.max(s.r ? s.lo : s.blo, s.blo);
  var hi = Math.min(s.r ? s.hi : s.bhi, s.bhi);
  var dec = isFinite(s.d) ? Math.min(s.d, 3) : 0;
  var span = hi - lo;
  /* One raw count where a person could actually use that many stops, and a
     round number they could read off a scale where they could not. */
  var step = dec > 0 ? Math.pow(10, -dec) : 1;
  if(span > 0 && span / step > 2000) step = niceStep(span / 200);
  return {label:prettyName(ref), sig:ref, unit:s.u || '', lo:lo, hi:hi,
          step:step, preset:(lo <= 0 && hi >= 0) ? 0 : lo, dec:dec,
          cyclic:0, raw:false, style:txStyleFor(s, span), choices:'',
          msel:'', mxc:null};
}

/* Is this message one whose payload depends on a selector? */
function isMuxMsg(name){
  var out = false;
  DBC.m.forEach(function(m){ if(m.n === name && m.mux) out = true; });
  return out;
}

/* Adds every signal of one message. Returns what it did, so the caller can
   report on one message or on all of them in one sentence. */
function fillFromMessage(m, map){
  map = map || TXED;
  var taken = {}, sel = overrideSelector(map, m.n);
  Object.keys(map).forEach(function(k){ taken[map[k].sig] = 1; });

  /* Two signals of the message are never offered as values.
     - The SELECTOR, declared or named by hand: the logger writes it from the
       code of whatever payload is being sent, which is the only way it can be
       right every time.
     - A PLAIN signal of a multiplexed message: it rides in every frame the
       message sends, so it belongs to no one selector code and this build has
       nowhere to put it. Decoding still shows it; only writing is refused, and
       the caller is told rather than left to find out on the bus. */
  var r = {added:0, full:false, selector:'', plain:[]};
  var want = [];
  m.s.forEach(function(s){
    if(m.mux && s.mx === -2){ r.selector = s.n; return; }
    if(sel && s.n === sel)   { r.selector = s.n; return; }
    if(m.mux && s.mx === -1) { r.plain.push(s.n); return; }
    if(taken[m.n + '.' + s.n]) return;
    want.push(s);
  });
  if(!want.length) return r;

  /* All of it or none of it. Half a frame set up is a frame that still goes
     out, carrying the signals nobody configured as zeros - a command that
     looks complete and is not. Better to add nothing and say why. */
  var free = [];
  for(var i = 0; i < MAXSEND && free.length < want.length; i++){
    if(!map[i]) free.push(i);
  }
  if(free.length < want.length){ r.full = true; return r; }

  want.forEach(function(s, k){
    var t = txFromSignal(m.n + '.' + s.n, s);
    if(sel){ t.msel = sel; t.mxc = 0; }
    map[free[k]] = t;
    r.added++;
  });
  return r;
}

/* Every frame in a setup made whole again.
 *
 * The invariant is that a setup holds whole frames and never parts of one, and
 * the page enforces it wherever it can. It cannot enforce it on a setup file
 * written before the rule, nor on one carried across to a frame map where the
 * message has since gained a signal. So on load the missing values are added
 * at their own defaults, and a frame that cannot be completed in the room this
 * build has is dropped whole rather than left half-described. */
function completeFrames(map){
  var r = {added:0, dropped:0, names:[]};
  if(!DBC.m.length) return r;

  var msgs = {};
  Object.keys(map).forEach(function(k){
    var t = map[k];
    if(t && t.sig && !t.raw) msgs[msgOf(t.sig)] = 1;
  });

  Object.keys(msgs).forEach(function(name){
    DBC.m.forEach(function(m){
      if(m.n !== name) return;
      var got = fillFromMessage(m, map);
      if(got.added){
        r.added += got.added;
        if(r.names.indexOf(name) < 0) r.names.push(name);
      }
      if(got.full){
        Object.keys(map).forEach(function(k){
          if(map[k] && map[k].sig && msgOf(map[k].sig) === name){
            delete map[k];
            r.dropped++;
          }
        });
        if(r.names.indexOf(name) < 0) r.names.push(name);
      }
    });
  });
  return r;
}

function txFillFromMap(){
  var pick = q('txfillmsg').value;

  /* With a role set, only what this logger transmits: writing a frame the ECU
     is the one sending means two nodes talking over each other on one id. */
  var list;
  if(pick === 'all'){
    list = DBC.m.filter(function(m){
      return (!CFG.role || m.tx === CFG.role) && m.s.length;
    });
    if(!list.length){
      toast('Nothing to add', CFG.role
        ? 'Nothing in the frame map is sent by ' + CFG.role
        : 'The frame map has no messages', 'bad');
      return;
    }
  } else {
    var m = DBC.m[+pick];
    if(!m){ toast('Nothing chosen', 'Pick a message first', 'bad'); return; }
    list = [m];
  }

  var added = 0, sel = '', names = [], short = [], plain = [];
  list.forEach(function(m){
    var r = fillFromMessage(m);
    added += r.added;
    if(r.selector) sel = r.selector;
    if(r.full) short.push(m.n);
    if(r.added) names.push(m.n);
    r.plain.forEach(function(n){ plain.push(m.n + '.' + n); });
  });

  renderTxEdit();
  if(short.length){
    toast('Room ran out', added + ' added. ' + short.join(', ') + ' would not '
          + 'fit whole, and half a frame is not a command — this build stores '
          + MAXSEND + ' values in total', 'bad');
  } else if(plain.length && !added){
    toast('Nothing to add', plain.join(', ') + ' ' + (plain.length > 1
          ? 'are in every frame their message sends, under no selector code, '
          : 'is in every frame its message sends, under no selector code, ')
          + 'so this build cannot write ' + (plain.length > 1 ? 'them' : 'it')
          + '. Decoding is unaffected', 'bad');
  } else if(!added){
    toast('Nothing to add', 'Everything those messages carry is already here',
          'ok');
  } else if(plain.length){
    toast('Filled, with one exception', added + ' value(s) added from '
          + names.join(', ') + '. ' + plain.join(', ') + ' left out — in every '
          + 'frame its message sends, under no selector code, so this build '
          + 'cannot write it', 'bad');
  } else if(sel){
    toast('Filled from the frame map', added + ' value(s) added from '
          + names.join(', ') + '. ' + sel + ' is not in the list — it is '
          + 'written automatically, with the right code for whichever value '
          + 'you send', 'ok');
  } else {
    toast('Filled from the frame map', added + ' value(s) added from '
          + names.join(', ') + ' — check how each one is picked before you go '
          + 'out', 'ok');
  }
}

/* Which bus the TX editor is currently offering signals from. Values already
   set up for the other bus are still listed and still saved - this only
   decides what a NEW value can be built out of. */
var TXBUS = 1;

function renderTxBusPicker(){
  var box = q('txbus');
  if(!box) return;
  box.innerHTML = '';
  for(var i = 1; i <= NBUS; i++){
    (function(n){
      var b = el('button', 'bussel' + (TXBUS === n ? ' on' : ''), 'CAN ' + n);
      b.onclick = function(){
        if(TXBUS === n) return;
        TXBUS = n;
        useDbc(n, function(){ renderTxBusPicker(); openTxEditBody(); });
      };
      box.appendChild(b);
    })(i);
  }
}

function openTxEdit(){
  TXBUS = BUS;
  return loadDbc(TXBUS).then(function(){
    renderTxBusPicker();
    return openTxEditBody();
  });
}

function openTxEditBody(){
  return Promise.resolve().then(function(){
    if(!TXED || !Object.keys(TXED).length) TXED = JSON.parse(JSON.stringify(CFG.tx));

    /* A setup written before the whole-frame rule, or against a frame map that
       has since changed, is made whole here rather than left to send frames
       with unconfigured signals in them. */
    var fix = completeFrames(TXED);
    if(fix.added || fix.dropped){
      toast('Frames completed', [
        fix.added   ? fix.added + ' value(s) added' : '',
        fix.dropped ? fix.dropped + ' dropped for want of room' : ''
      ].filter(Boolean).join(', ') + ' — ' + fix.names.join(', ')
        + ': a frame goes out whole, so it is set up whole',
        fix.dropped ? 'bad' : 'ok');
    }

    var sel = q('txfillmsg');
    sel.innerHTML = '';
    if(!DBC.m.length){
      sel.appendChild(el('option', null, 'no frame map loaded'));
      sel.disabled = true;
      q('txfill').disabled = true;
    } else {
      sel.disabled = false;
      q('txfill').disabled = false;

      /* The whole lot in one press, which is what most people want: a bus
         usually has one or two command frames and no reason to add them one
         at a time. */
      var usable = DBC.m.filter(function(m){
        return (!CFG.role || m.tx === CFG.role) && m.s.length;
      });
      var all = el('option', null, CFG.role
        ? 'every message ' + CFG.role + ' sends  (' + usable.length + ')'
        : 'every message in the frame map  (' + usable.length + ')');
      all.value = 'all';
      sel.appendChild(all);

      /* This logger's own messages first, the rest marked with who sends them,
         because writing a frame somebody else already sends is nearly always a
         mistake - and blocking it outright would be wrong on a bus where the
         node is simply not powered. */
      var order = DBC.m.map(function(m, i){ return {m:m, i:i}; });
      if(CFG.role){
        order.sort(function(a, b){
          return (b.m.tx === CFG.role ? 1 : 0) - (a.m.tx === CFG.role ? 1 : 0);
        });
      }
      order.forEach(function(e2){
        var m = e2.m, mine = !CFG.role || m.tx === CFG.role;
        var o = el('option', null, m.n + '  ' + m.id + '  ('
                   + m.s.length + ' signal' + (m.s.length === 1 ? '' : 's') + ')'
                   + (mine ? '' : '  — sent by ' + (m.tx || 'someone else')));
        o.value = e2.i;
        sel.appendChild(o);
      });

      /* The button said "in this message" whatever the list was set to, which
         reads as a contradiction when the list says every message. */
      sel.onchange = function(){
        q('txfill').textContent =
          sel.value !== 'all'  ? 'Add every signal in this message' :
          CFG.role             ? 'Add every signal ' + CFG.role + ' sends'
                               : 'Add every signal in every message';
      };
      sel.onchange();
    }

    renderTxEdit();
    q('txsheet').classList.add('on');
  });
}

/* ==========================================================================
 *  Wiring
 * ======================================================================== */
q('tabs').addEventListener('click', function(e){
  var b = e.target.closest('button');
  if(b) showTab(b.dataset.tab);
});

q('customize').onclick = function(){ setEdit(true); };

/* ---- health tile details on a phone (v2.1.54) ---------------------------
   The strip hides each tile's .sub line to fit five across; a tap shows it in
   #hdet, kept live while it is open. A second tap on the same tile closes. */
var s_hsel = null;
function hdetRefresh(){
  if(!s_hsel) return;
  var sub = s_hsel.querySelector('.sub'), big = s_hsel.querySelector('.big');
  q('hdet_t').textContent = s_hsel.querySelector('h2').textContent + ' - ' + (big ? big.textContent : '');
  q('hdet_s').textContent = (sub && sub.textContent) || 'no detail';
}
document.querySelectorAll('.grid5 .card').forEach(function(c){
  c.addEventListener('click', function(){
    if(!window.matchMedia('(max-width:560px)').matches) return;
    if(s_hsel) s_hsel.classList.remove('sel');
    if(s_hsel === c){ s_hsel = null; q('hdet').hidden = true; return; }
    s_hsel = c; c.classList.add('sel'); q('hdet').hidden = false; hdetRefresh();
  });
});

/* ---- Share logs (v2.1.54) -----------------------------------------------
   The board lists the latest recording's .log/.meta and serves them in 32 KB
   pieces; the zip is built HERE, deflated by the browser when it can
   (CompressionStream), stored otherwise. Then the phone's share sheet if the
   browser offers one for files, else a normal download. */
var CRCT = (function(){ var t = new Uint32Array(256);
  for(var n = 0; n < 256; n++){ var c = n; for(var k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1); t[n] = c >>> 0; }
  return t; })();
function crc32(u8){ var c = 0xFFFFFFFF; for(var i = 0; i < u8.length; i++) c = CRCT[(c ^ u8[i]) & 255] ^ (c >>> 8); return (c ^ 0xFFFFFFFF) >>> 0; }
async function deflate(u8){
  if(typeof CompressionStream === 'undefined') return null;
  try {
    var cs = new CompressionStream('deflate-raw');
    var out = new Response(new Blob([u8]).stream().pipeThrough(cs));
    return new Uint8Array(await out.arrayBuffer());
  } catch(e){ return null; }
}
async function makeZip(files){          /* files: [{name, data:Uint8Array}] */
  var parts = [], central = [], off = 0, enc = new TextEncoder();
  var now = new Date();
  var dt = ((now.getHours() << 11) | (now.getMinutes() << 5) | (now.getSeconds() >> 1)) & 0xFFFF;
  var dd = (((now.getFullYear() - 1980) << 9) | ((now.getMonth() + 1) << 5) | now.getDate()) & 0xFFFF;
  for(var i = 0; i < files.length; i++){
    var f = files[i], nm = enc.encode(f.name), crc = crc32(f.data);
    var z = await deflate(f.data), method = 8;
    if(!z || z.length >= f.data.length){ z = f.data; method = 0; }
    var h = new DataView(new ArrayBuffer(30));
    h.setUint32(0, 0x04034b50, true); h.setUint16(4, 20, true); h.setUint16(6, 0x0800, true);
    h.setUint16(8, method, true); h.setUint16(10, dt, true); h.setUint16(12, dd, true);
    h.setUint32(14, crc, true); h.setUint32(18, z.length, true); h.setUint32(22, f.data.length, true);
    h.setUint16(26, nm.length, true); h.setUint16(28, 0, true);
    parts.push(h.buffer, nm, z);
    var c = new DataView(new ArrayBuffer(46));
    c.setUint32(0, 0x02014b50, true); c.setUint16(4, 20, true); c.setUint16(6, 20, true);
    c.setUint16(8, 0x0800, true); c.setUint16(10, method, true); c.setUint16(12, dt, true);
    c.setUint16(14, dd, true); c.setUint32(16, crc, true); c.setUint32(20, z.length, true);
    c.setUint32(24, f.data.length, true); c.setUint16(28, nm.length, true);
    c.setUint32(42, off, true);
    central.push(c.buffer, nm);
    off += 30 + nm.length + z.length;
  }
  var csize = 0; central.forEach(function(b){ csize += b.byteLength; });
  var e = new DataView(new ArrayBuffer(22));
  e.setUint32(0, 0x06054b50, true); e.setUint16(8, files.length, true); e.setUint16(10, files.length, true);
  e.setUint32(12, csize, true); e.setUint32(16, off, true);
  return new Blob(parts.concat(central, [e.buffer]), {type: 'application/zip'});
}
var s_shareStat = {pieces: 0, busy: 0, cut: 0};   /* last share: for tests and the console */
async function fetchLogFile(name, size, prog){
  var out = new Uint8Array(size), off = 0, tries = 0;
  while(off < size){
    if(s_shareCancel) throw new Error('cancelled');
    var r = null, b = null;
    try {
      r = await fetch('/api/logs/get?f=' + encodeURIComponent(name) + '&off=' + off + '&len=16384' + (s_shareDir ? '&dir=' + s_shareDir : ''), {cache: 'no-store'});
      if(r.ok) b = new Uint8Array(await r.arrayBuffer());
    } catch(e){ r = null; }        /* cut short: the board gave up on a slow send */
    if(!r) s_shareStat.cut++; else if(r.status === 503) s_shareStat.busy++; else s_shareStat.pieces++;
    if((!r || r.status === 503) && tries++ < 600){ shpBusy(); await new Promise(function(ok){ setTimeout(ok, 400); }); continue; }
    if(!r) throw new Error(name + ': no answer');
    if(!r.ok) throw new Error(name + ': HTTP ' + r.status);
    if(!b.length) break;
    out.set(b.subarray(0, Math.min(b.length, size - off)), off);
    off += b.length; tries = 0;
    prog(b.length);
  }
  return out.subarray(0, off);
}
var s_shareCancel = false, s_shareRec = false;
/* test only: /?sharedir=rec0033 shares that older recording (see shareFolder) */
var s_shareDir = (location.search.match(/[?&]sharedir=(rec[0-9]{1,5})/) || [])[1] || '';
function shpSize(n){ return n >= 1048576 ? (n / 1048576).toFixed(1) + ' MB' : Math.max(1, Math.round(n / 1024)) + ' KB'; }
function shpTime(s){ s = Math.max(1, Math.round(s)); return s < 60 ? s + ' s' : Math.floor(s / 60) + ':' + ('0' + s % 60).slice(-2) + ' min'; }
function shpShow(on){ q('shprog').hidden = !on; q('shprog').classList.remove('zip'); if(on){ q('shp_bar').style.width = '0'; q('shp_t').textContent = 'Reading logs'; q('shp_eta').textContent = 'starting...'; q('shp_s').textContent = '\u00a0'; } }
function shpUpdate(got, total){
  var pct = Math.min(100, 100 * got / Math.max(total, 1)), sec = (Date.now() - s_shareStat.t0) / 1000;
  q('shp_bar').style.width = pct.toFixed(1) + '%';
  q('shp_t').textContent = 'Reading ' + Math.floor(pct) + '%';
  q('shp_s').textContent = shpSize(got) + ' of ' + shpSize(total) + (s_shareRec && total > 1048576 ? ' - the recording keeps running and has priority, so this can take minutes' : '');
  /* ETA only once there is a few seconds of rate to go on */
  q('shp_eta').textContent = (sec > 3 && got > 0) ? 'about ' + shpTime((total - got) / (got / sec)) + ' left' : 'estimating...';
}
function shpBusy(){ q('shp_eta').textContent = 'board busy, waiting...'; }
var s_sharing = false, s_ready = null;     /* s_ready: a zip waiting for a 2nd tap */
async function shareFile(file){
  await navigator.share({files: [file], title: file.name});
  toast('Logs shared', ' ' + file.name);
}
q('sharelogs').onclick = async function(){
  if(s_sharing) return;
  if(s_ready){                                /* a fresh tap: the share sheet is allowed now */
    var f0 = s_ready; s_ready = null; q('sharelogs').textContent = 'Share logs';
    try { await shareFile(f0); }
    catch(e){ if(!e || e.name !== 'AbortError') toast('Share logs failed', ' ' + (e && e.message ? e.message : e), 'bad'); }
    return;
  }
  var btn = q('sharelogs'), label = btn.textContent;
  s_sharing = true; s_shareCancel = false; btn.disabled = true; shpShow(true);
  s_shareStat = {pieces: 0, busy: 0, cut: 0, t0: Date.now()};
  try {
    var L = await (await fetch('/api/logs/list' + (s_shareDir ? '?dir=' + s_shareDir : ''), {cache: 'no-store'})).json();
    if(!L.dir || !L.files.length) throw new Error('no recording on the card yet');
    s_shareRec = !!L.rec;
    var total = 0, got = 0; L.files.forEach(function(f){ total += f.s; });
    shpUpdate(0, total);
    var files = [];
    for(var i = 0; i < L.files.length; i++){
      var f = L.files[i];
      var data = await fetchLogFile(f.n, f.s, function(n){
        got += n; shpUpdate(got, total);
        btn.textContent = 'Reading ' + Math.floor(100 * got / Math.max(total, 1)) + '%'; });
      files.push({name: L.dir + '/' + f.n, data: data});
    }
    btn.textContent = 'Zipping...';
    q('shprog').classList.add('zip'); q('shp_t').textContent = 'Zipping'; q('shp_eta').textContent = '';
    var blob = await makeZip(files);
    var fname = 'can-logger-' + L.dir + '-logs.zip';
    var file = new File([blob], fname, {type: 'application/zip'});
    if(navigator.canShare && navigator.canShare({files: [file]})){
      try { await shareFile(file); return; }
      catch(e){
        if(e && e.name === 'AbortError') return;
        /* Reading took too long after the tap for the browser to still allow
           the share sheet: keep the zip, and the next tap shares it. */
        if(e && e.name === 'NotAllowedError'){ s_ready = file; label = 'Tap to share'; return; }
      }
    }
    var a = document.createElement('a');
    a.href = URL.createObjectURL(blob); a.download = fname;
    document.body.appendChild(a); a.click(); a.remove();
    setTimeout(function(){ URL.revokeObjectURL(a.href); }, 60000);
    toast('Logs saved', ' ' + fname + ' (' + Math.round(blob.size / 1024) + ' KB) - share it from Downloads');
  } catch(e){
    if(s_shareCancel){ toast('Share logs cancelled', ''); return; }
    toast('Share logs failed', ' ' + (e && e.message ? e.message : e), 'bad');
  } finally {
    s_sharing = false; btn.disabled = false; btn.textContent = label;
    shpShow(false);
  }
};
q('shp_cancel').onclick = function(){ s_shareCancel = true; q('shp_eta').textContent = 'cancelling...'; };
q('donedit').onclick   = function(){ setEdit(false); };
q('colplus').onclick   = function(){ step('cols', 1); };
q('colminus').onclick  = function(){ step('cols', -1); };
q('rowplus').onclick   = function(){ step('rows', 1); };
q('rowminus').onclick  = function(){ step('rows', -1); };
q('fillmap').onclick   = function(){ fillCells('map'); };
q('fillbus').onclick   = function(){ fillCells('bus'); };

q('clearcfg').onclick = function(){
  if(!confirm('Remove every cell from the dashboard?\n\nValues on the Send tab '
              + 'are not affected.')) return;
  CFG.cells = {};
  renderGrid();
  markDirty();
};

/* Export and import are deliberately NOT dashboard-only. /dash.cfg is one file
   describing the whole setup - the grid AND the values that can be sent - so
   the same pair of buttons appears wherever the operator is standing, and both
   ends of it round-trip everything. Hooked by class, not id, because the same
   control exists in more than one place on the page. */
function exportSetup(){
  /* Downloads what the LOGGER holds, not what this browser thinks it holds, so
     an export is always exactly what is on the card.

     A BUNDLE, not dash.cfg alone. The layout names signals as
     "Message.Signal", so a layout on its own is half a setup: carried to
     another logger without the maps it was built against, every cell reads
     "unknown". /api/bundle returns the frame maps and the layout together,
     plus the DBC_NAME_MAX this firmware was built with, and the logger unpacks
     it at boot - so moving a setup is copying one file instead of three that
     have to match. */
  fetch('/api/bundle').then(function(r){ return r.blob(); }).then(function(b){
    var a = el('a');
    a.href = URL.createObjectURL(b);
    a.download = 'logger.bundle';
    a.click();
    setTimeout(function(){ URL.revokeObjectURL(a.href); }, 2000);
  }).catch(function(){
    /* An older firmware has no /api/bundle. Fall back to the layout alone
       rather than leaving the button dead. */
    fetch('/api/dash/cfg').then(function(r){ return r.text(); }).then(function(t){
      var a = el('a');
      a.href = URL.createObjectURL(new Blob([t], {type:'text/plain'}));
      a.download = 'dash.cfg';
      a.click();
      setTimeout(function(){ URL.revokeObjectURL(a.href); }, 2000);
    });
  });
}
function importSetup(){ q('filepick').click(); }

document.querySelectorAll('.cfgexport').forEach(function(b){ b.onclick = exportSetup; });
document.querySelectorAll('.cfgimport').forEach(function(b){ b.onclick = importSetup; });

/* ---- which node this logger is, and where the frame map comes from -------
   Asked FIRST, because both Fill buttons are useless without it and useless in
   a way that is not obvious: they quietly offer the wrong half. It sat in the
   setup-file sheet once, which is the last thing anyone opens, so by the time
   you met it the work it would have saved was already done by hand. */
function roleName(){ return CFG.role || ''; }

function renderRoleBtn(){
  q('rolebtn').textContent = 'Role: ' + (CFG.role || 'none');
  q('rolebtn').classList.toggle('set', !!CFG.role);
}

function setRole(v){
  CFG.role = v || '';
  renderRoleBtn();
  renderRoleSheet();
  renderSend();          /* the Send tab's Fill list depends on it */
  markDirty();
}

function renderRoleSheet(){
  var list = q('rolelist'), note = q('rolenote');
  list.innerHTML = '';

  var counts = {};
  DBC.m.forEach(function(m){ if(m.tx) counts[m.tx] = (counts[m.tx] || 0) + 1; });
  var nodes = DBC.nodes || [];

  /* Skip first and always available. On a machine that already works, none of
     the nodes in the file IS this logger, and that is the common case. */
  var skip = el('button', CFG.role ? null : 'pri',
                'Skip — I am only listening');
  skip.onclick = function(){ setRole(''); };
  list.appendChild(skip);

  nodes.forEach(function(n){
    var k = counts[n] || 0;
    var b = el('button', CFG.role === n ? 'pri' : null,
               n + '  (sends ' + k + ' message' + (k === 1 ? '' : 's') + ')');
    b.onclick = function(){ setRole(n); };
    list.appendChild(b);
  });

  if(!nodes.length){
    note.innerHTML = 'This frame map names no nodes in a <code>BU_</code> line, '
      + 'so there is nothing to choose from — both Fill buttons will offer '
      + 'everything.';
    return;
  }
  if(CFG.role){
    var mine = DBC.m.filter(function(m){ return m.tx === CFG.role; })
                    .map(function(m){ return m.n; });
    note.innerHTML = mine.length
      ? 'Fill on the Send tab offers <b>' + mine.join('</b>, <b>')
        + '</b>. Fill on the dashboard offers everything else.'
      : 'Nothing in this frame map is sent by <b>' + CFG.role + '</b>, so there '
        + 'is nothing for this logger to write.';
  } else {
    note.innerHTML = 'Skipped — both Fill buttons offer every message, and you '
      + 'sort out which is which. That is the right answer when you are '
      + 'recording a machine that already works.';
  }
}

function openRole(){
  /* Returns the promise: the sheet is only correct once the frame map has
     arrived, and callers - including the screenshot tool - have to be able to
     wait for that rather than catching it half-built. */
  return loadDbc().then(function(){
    renderRoleSheet();
    q('rolesheet').classList.add('on');
  });
}

q('rolebtn').onclick   = openRole;
q('role_close').onclick = function(){ q('rolesheet').classList.remove('on'); };
q('rolesheet').onclick  = function(e){
  if(e.target === q('rolesheet')) q('rolesheet').classList.remove('on');
};

/* Each button carries its own target. Uploading replaces one bus's frame map
   and drops every dashboard cell that map cannot account for, so which bus it
   is about has to be readable BEFORE the click, not explained in the toast
   afterwards - which is why there is a button per bus instead of one that
   follows the Bus tab. The file picker is shared, so the bus that was pressed
   is remembered here for the change handler that fires later. */
var DBCTARGET = 1;

Array.prototype.forEach.call(document.querySelectorAll('.dbcbtn'),
  function(b){
    b.onclick = function(){
      DBCTARGET = busOr(b.dataset.bus);
      q('dbcpick').click();
    };
  });

q('dbcpick').onchange = function(){
  var f = q('dbcpick').files[0];
  if(!f) return;
  q('dbcpick').value = '';

  /* Multipart, so the logger can stream it to the card a chunk at a time - a
     real machine's .dbc is ninety kilobytes and would not fit comfortably in
     its heap all at once. */
  var fd = new FormData();
  fd.append('file', f, f.name);

  var target = DBCTARGET;
  toast('Sending the frame map for CAN ' + target,
        f.name + ' — ' + Math.round(f.size / 1024) + ' KB', 'ok');

  fetch('/api/dbc?bus=' + target, {method:'POST', body:fd})
    .then(function(r){ return r.json(); })
    .then(function(d){
      if(!d.ok && !d.partial){   /* partial: on the card, but it needs a restart */
        toast('Frame map not loaded', d.err || 'the logger refused it', 'bad');
        return;
      }
      /* A different frame map is a different bus. The logger has already
         thrown out every cell, sendable value and role the new file cannot
         account for, and saved what survived - so the setup is RE-READ here
         rather than pruned a second time in the browser. Two copies pruning
         themselves independently is exactly how a page holding the old layout
         gets to write it back over a card that had just been cleaned. */
      /* Forced, because this bus's cached map is exactly the one that just
         changed. The other bus's cache is untouched and stays valid. */
      DBCS[target - 1] = null;
      return loadDbc(target, true).then(loadCfg).then(function(){
        toast('Frame map loaded for CAN ' + target,
              d.messages + ' message(s), ' + d.signals + ' signal(s)'
              + (d.errors ? ', ' + d.errors + ' line(s) unreadable' : '')
              + (d.dropped ? ' — ' + d.dropped + ' item(s) from the old map '
                        + 'removed' : ''), 'ok');
        /* The map just changed, so the memory answer changed with it. This
           is the whole reason the badge exists: it used to be computed once,
           in the terminal, against whatever .dbc was on the command line, and
           a map loaded from this button never touched it. */
        loadWebSurv();
        if(d.partial){ dbcPartial(d); return; }
        /* Straight into the question that has to be answered before either
           Fill button is worth pressing. */
        return openRole();
      });
    })
    .catch(function(){
      toast('Frame map not loaded', 'the logger did not answer', 'bad');
    });
};

/* ---------------------------------------------------------------------------
 *  Will this page still be reachable while the logger records?
 *
 *  Answered by /api/websurvival, which the design tools and the logger both
 *  serve but not with the same thing:
 *
 *    the preview   PREDICTS, from the .dbc files, for all three name_max
 *                  settings, and can therefore offer to change them
 *    the logger    REPORTS the block it actually came up with, because it
 *                  knows its own and cannot rebuild itself to try another
 *
 *  So the page renders whatever rows it is given and only shows the
 *  name_max control when the server says choosing is possible. A logger that
 *  predates the endpoint answers 404, and the badge simply stays blank rather
 *  than the header filling with an error nobody can act on.
 * -------------------------------------------------------------------------*/
var WEBSURV = null;

function webBadge(){
  var b = q('webbtn');
  if(!b) return;
  if(!WEBSURV){ b.textContent = 'Web UI: —'; b.className = 'hbtn'; return; }
  b.textContent = 'Web UI: ' + (WEBSURV.guaranteed ? 'OK' : 'AT RISK');
  b.className = 'hbtn ' + (WEBSURV.guaranteed ? 'good' : 'bad');
}

function loadWebSurv(){
  return fetch('/api/websurvival').then(function(r){
    if(!r.ok) throw 0;
    return r.json();
  }).then(function(d){
    WEBSURV = d; webBadge(); return d;
  }).catch(function(){ WEBSURV = null; webBadge(); return null; });
}

function drawWebSheet(){
  var d = WEBSURV;
  q('webdot').className = 'dot ' + (!d ? '' : (d.guaranteed ? 'ok' : 'bad'));
  q('webhead').textContent = !d ? 'not available on this logger'
                                : (d.guaranteed ? 'GUARANTEED' : 'NOT GUARANTEED');
  q('webwhy').textContent = d ? (d.why || '') : '';

  /* The three settings, each with what it would cost and whether it clears.
     Shown even when the current one is fine: seeing that 64 would not clear it
     is how somebody decides to leave 32 alone. */
  var nm = q('webnm');
  nm.textContent = '';
  var rows = (d && d.options) || [];
  q('webnmcard').style.display = rows.length ? '' : 'none';
  rows.forEach(function(o){
    /* .bussel is the selector style the Send tab already uses for "which
       bus", so this looks like every other choice on the page rather than
       introducing a fourth kind of button. */
    var b = el('button', 'bussel' + (o.chosen ? ' on' : ''),
               String(o.name_max));
    b.title = o.block + ' bytes, '
            + (o.guaranteed ? 'guaranteed' : 'not guaranteed');
    var w = b;
    if(d.can_choose && !o.chosen){
      b.onclick = function(){
        fetch('/api/websurvival?name_max=' + o.name_max, {method:'POST'})
          .then(function(r){ return r.json(); })
          .then(function(x){
            if(!x || !x.ok){
              toast('Not changed', (x && x.err) || 'the tool refused it', 'bad');
              return;
            }
            return loadWebSurv().then(function(){
              drawWebSheet();
              toast('Longest name is now ' + o.name_max,
                    'names longer than that are abbreviated', 'ok');
            });
          });
      };
    } else if(!d.can_choose){
      b.disabled = true;
      b.title = 'this is what the logger was built with - '
              + 'change it in the design tool and reflash';
    }
    nm.appendChild(w);
  });
  if(rows.length){
    var legend = el('div', 'sub',
      rows.map(function(o){
        return o.name_max + ': ' + o.block + ' B '
             + (o.guaranteed ? 'ok' : 'at risk');
      }).join('   ·   '));
    legend.style.marginTop = '8px';
    nm.parentNode.appendChild(legend);
  }

  /* The way out, when there is one. Every remedy the tool offers has already
     been checked to actually reach GUARANTEED - an instruction that does not
     fix it is worse than none. */
  var fx = q('webfix');
  fx.textContent = '';
  var rem = (d && d.remedies) || [];
  if(rem.length){
    var c = el('div', 'card');
    c.appendChild(el('h2', null, 'Any one of these makes it certain'));
    rem.forEach(function(r){ c.appendChild(el('div', 'sub', '· ' + r.text)); });
    fx.appendChild(c);
  }
  q('web_trim').style.display =
    (d && d.can_trim && !d.guaranteed) ? '' : 'none';
}

q('webbtn').onclick = function(){
  loadWebSurv().then(function(){
    drawWebSheet();
    q('websheet').classList.add('on');
  });
};
q('web_close').onclick = function(){ q('websheet').classList.remove('on'); };
q('websheet').onclick  = function(e){
  if(e.target === q('websheet')) q('websheet').classList.remove('on');
};

/* Prunes the map, abbreviates what is left, rewrites the layout references to
   match, and hands back one bundle. The messages the layout USES are never
   dropped - the rest go largest first - so trimming cannot empty the dashboard
   that is being designed. */
q('web_trim').onclick = function(){
  toast('Trimming the frame map', 'pruning, abbreviating and rewriting refs');
  fetch('/api/websurvival/trim', {method:'POST'})
    .then(function(r){ return r.json(); })
    .then(function(d){
      if(!d || !d.ok){
        /* Nothing was changed, and the reason matters more than the failure:
           pruning cannot rescue every map, and the message names the setting
           that would. Kept as a toast rather than an alert so it can be read
           beside the three name_max rows it is talking about. */
        toast('Nothing was changed',
              (d && d.err) || 'the tool refused it', 'bad');
        return;
      }
      return loadWebSurv().then(function(){
        drawWebSheet();
        /* BOTH buses. Trimming drops the largest messages across both maps, so
           reloading only CAN 1 leaves the Send tab and the cell pickers
           offering signals from a CAN 2 map that no longer has them. The cfg
           is re-read after, because the logger has already pruned it and
           rewritten its references to the abbreviated names. */
        DBCS[0] = null; DBCS[1] = null;
        Promise.all([loadDbc(1, true), loadDbc(2, true)]).then(loadCfg);
        /* Deliberately NOT reporting how many layout items went with the
           messages, though the trim response carries the number. That field
           exists only on the design tool, and the page is served by the logger
           too - a page reading a field no firmware handler produces is exactly
           what run_tests.sh checks for, and weakening that check to allow one
           convenience would cost more than the sentence is worth. The reload
           below redraws the layout, so the change is visible anyway. */
        toast('Frame map trimmed',
              d.signals + ' signal(s) kept, ' + d.dropped + ' dropped'
              + ' — now guaranteed', 'ok');
      });
    })
    .catch(function(){ toast('Not trimmed', 'the tool did not answer', 'bad'); });
};

q('setupbtn').onclick = function(){
  /* Counted from the logger's own copy, not this browser's, so the sheet
     reports what would actually be exported. */
  Promise.all([loadDbc(), fetch('/api/dash/cfg').then(function(r){
    return r.text();
  })]).then(function(res){
    var t = res[1];
    var c = (t.match(/^cell /gm) || []).length;
    var v = (t.match(/^send /gm) || []).length;
    q('cfgsummary').textContent = c + ' dashboard cell' + (c === 1 ? '' : 's')
                                + ' · ' + v + ' sendable value' + (v === 1 ? '' : 's');
    q('cfgbytes').textContent = t.length + ' bytes of /dash.cfg';
    q('cfgsheet').classList.add('on');
  });
};
q('cfg_close').onclick = function(){ q('cfgsheet').classList.remove('on'); };
q('cfgsheet').onclick = function(e){
  if(e.target === q('cfgsheet')) q('cfgsheet').classList.remove('on');
};

q('filepick').onchange = function(){
  var f = q('filepick').files[0];
  if(!f) return;
  f.text().then(function(t){
    return fetch('/api/dash/cfg', {method:'POST', body:t});
  }).then(function(){
    q('filepick').value = '';
    return loadCfg();   /* redraws the grid AND the Send tab */
  }).then(function(){
    var cells = Object.keys(CFG.cells).length,
        sends = Object.keys(CFG.tx).length;
    q('cfgsheet').classList.remove('on');
    toast('Imported', cells + ' dashboard cell(s) and ' + sends
          + ' sendable value(s) are now on the card', 'ok');
  });
};

q('sfilter').oninput = function(){ renderSignalList(q('sfilter').value); };

/* The Bus tab's controller selector. Repaints immediately from the next poll
   rather than waiting for it, so a tap feels like it did something. */
Array.prototype.forEach.call(q('buspick').querySelectorAll('.bussel'),
  function(b){
    b.onclick = function(){
      var n = parseInt(b.dataset.bus, 10);
      if(!(n >= 1 && n <= NBUS) || n === BUS) return;
      BUS = n;
      Array.prototype.forEach.call(q('buspick').querySelectorAll('.bussel'),
        function(o){ o.classList.toggle('on', +o.dataset.bus === BUS); });
      q('sigs').innerHTML = '<tr><td colspan="4">loading...</td></tr>';
      q('ids').innerHTML  = '<tr><td colspan="5">loading...</td></tr>';
      pollStatus();
    };
  });
['f_label','f_unit','f_dec','f_lo','f_hi','f_warn','f_crit'].forEach(function(id){
  q(id).oninput = function(){ cfgFromFields(); refreshPreview(); };
});
q('f_lowbad').onchange = function(){ cfgFromFields(); refreshPreview(); };

q('e_cancel').onclick = closeEditor;
q('e_del').onclick = function(){
  removeCell(edSlot);
  closeEditor();
  renderGrid();
  markDirty();
};
q('e_ok').onclick = function(){
  cfgFromFields();
  if(!edCfg.sig){
    toast('Nothing chosen', 'Pick a signal for this cell first', 'bad');
    return;
  }
  CFG.cells[edSlot] = edCfg;
  closeEditor();
  renderGrid();
  markDirty();
};
q('sheet').onclick = function(e){ if(e.target === q('sheet')) closeEditor(); };

function toggleArm(){
  if(!CANTX){
    toast('Listen-only', 'This build cannot write to the bus. Set '
          + 'CAN_LISTEN_ONLY to 0 in config.h and reflash.', 'bad');
    return;
  }
  postForm('/api/tx/arm', {on:ARMED ? 0 : 1}).then(pollDash);
}
q('armbtn').onclick   = toggleArm;
q('stickbtn').onclick = toggleArm;

/* Show the pinned bar only once the real card has scrolled off. Watching the
   card itself rather than a scroll offset means it stays right whatever else
   is above it on the page. */
if(window.IntersectionObserver){
  new IntersectionObserver(function(es){
    var gone = es[0] && !es[0].isIntersecting;
    q('armstick').classList.toggle('on', !!gone && TAB === 'send');
  }, {threshold:0}).observe(q('armcard'));
}
q('rawsend').onclick = function(){
  var id = q('rawid').value.trim();
  var data = q('rawdata').value.replace(/[^0-9a-fA-F]/g, '');
  if(!id){ toast('Not sent', 'Enter an identifier', 'bad'); return; }
  if(data.length % 2){ toast('Not sent', 'The payload needs whole bytes', 'bad'); return; }
  /* A typed-in frame has no setpoint to take a bus from, so it goes out on the
     one the operator has selected - which the button label states. */
  postForm('/api/tx/send', {bus:RAWBUS, id:id, data:data}).then(pollDash);
};

/* Which bus the one-off frame goes out on. Its own selector rather than the
   Bus tab's, because typing a frame and reading a bus are separate acts and
   silently borrowing the other tab's selection is how the wrong ECU gets
   written to. */
var RAWBUS = 1;
function renderRawBus(){
  var box = q('rawbus');
  if(!box) return;
  box.innerHTML = '';
  for(var i = 1; i <= NBUS; i++){
    (function(n){
      var b = el('button', 'bussel' + (RAWBUS === n ? ' on' : ''), 'CAN ' + n);
      b.onclick = function(){ RAWBUS = n; renderRawBus(); };
      box.appendChild(b);
    })(i);
  }
}
renderRawBus();
q('editsend').onclick = openTxEdit;
q('tx_cancel').onclick = function(){ q('txsheet').classList.remove('on'); };
q('txfill').onclick = txFillFromMap;

q('tx_add').onclick = function(){
  var i = 0;
  while(TXED[i] && i < MAXSEND) i++;
  /* Stamped at creation. Everything downstream - the frame grouping, the
     signal lookup, the controller it is finally handed to - reads it from
     here, so getting it right once is the whole job. */
  if(i >= MAXSEND){
    toast('Full', 'This build stores ' + MAXSEND + ' saved values', 'bad');
    return;
  }
  TXED[i] = {label:'New value', sig:'', b:TXBUS, unit:'', lo:0, hi:100, step:1,
             preset:0, dec:null, cyclic:0, raw:false, style:'number',
             choices:''};
  renderTxEdit();
};
q('tx_ok').onclick = function(){
  CFG.tx = {};
  Object.keys(TXED).forEach(function(k){
    var t = TXED[k];
    if(t && t.label && (t.sig || t.raw)) CFG.tx[k] = t;
  });
  q('txsheet').classList.remove('on');
  renderSend();
  markDirty();
};

q('btn').onclick = function(){
  fetch(q('btn').className === 'stop' ? '/api/stop' : '/api/start', {method:'POST'});
  q('btn').textContent = '...';
};
q('rebootbtn').onclick = function(){
  if(!confirm('Restart the logger?\n\nAny running recording is closed and '
              + 'saved first. The next recording goes to a new file.')) return;
  fetch('/api/reboot', {method:'POST'});
  q('conn').textContent = 'restarting...';
  setTimeout(function(){ location.reload(); }, 8000);
};

window.addEventListener('hashchange', function(){
  showTab(location.hash.slice(1));
});
loadCfg().then(function(){ showTab(location.hash.slice(1) || 'dash'); });
/* Asked once at start-up, so the header carries the answer before anybody
   opens a sheet. A logger without the endpoint leaves the badge blank
   rather than showing an error - see loadWebSurv(). */
loadWebSurv();
/* The logger has no clock: this phone's is the only one in the cab. Sent once
   the page is up and every 10 minutes; the logger writes it into the .log
   once, so every CSV timestamp can be turned into real time afterwards. */
function sendClock(){ fetch('/api/time?ms=' + Date.now()).catch(function(){}); }
setTimeout(sendClock, 2000);
setInterval(sendClock, 600000);
</script>
</body></html>
)HTML";

/* ==========================================================================
 *  The parts, in order.
 * ======================================================================== */
const char *const PAGE_PARTS[] = {
  PAGE_1, PAGE_2, PAGE_3, PAGE_4, PAGE_4B, PAGE_5
};
const uint8_t PAGE_PART_COUNT = sizeof(PAGE_PARTS) / sizeof(PAGE_PARTS[0]);
