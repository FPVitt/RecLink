// nano_debug.h -- TEMPORARY extended logging for bringing up the Osmo Nano link.
//
//   >>> TO SWITCH IT OFF: set NANO_DEBUG to 0 below and rebuild. <<<
//
// With it on:
//   * the portal log (System tab -> Log -> Copy / Download, kept through reboots) gets the
//     link milestones, the GATT table, every command sent, every reply, the first frame of
//     each kind the camera sends, every status change, and a summary every 10 s;
//   * the USB serial console also gets the full hex of every frame in both directions
//     (too much for the 6 KB portal log, so it is not written there).
// The lines carry the camera's Bluetooth address and advert data; look before sharing.
#pragma once

#define NANO_DEBUG 1
