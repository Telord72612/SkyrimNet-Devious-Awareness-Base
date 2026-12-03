# Plan: narrate DD escape attempts

## The event

`zadLibs.SendDeviceEscapeEvent` (DD NG `zadLibs.psc:1430`):

```
ModEvent "DDI_DeviceEscapeAttempt": PushForm(inventoryDevice), PushForm(deviceKeyword), PushBool(successful)
```

Sent only from `zadEquipScript.Escape` (`:1099-1117`):

- **Player only.** `Escape` hard-codes `libs.PlayerRef`; the payload has no actor. NPC escapes (Better NPC Support) never send it; those already go through `OnDDZStruggle`.
- **Method not in the payload.** Struggle, lock pick and cut all call `Escape`.
- **No event when the chance is 0.** `Escape` returns early.
- **Success removes the device first**, then sends the event. `DDI_DeviceRemoved` and the DLL's removal path (aftermath block, DD SN AddOn's `DeviceOff` line if installed) fire as well.
- **Catastrophic failure** is rolled after the event, so it is not reported.
- Unforgiving Devices replaces `zadEquipScript` and does not send this event.

## Settings

New `mod/SKSE/Plugins/SkyrimNet/external/telord.dd-sn-database/settings/DDSN_Database.yaml`, read with `SkyrimNetApi.GetConfigString("Plugin_DDSN_Database", path, default)`:

| path | options | default |
|---|---|---|
| `escape_failed` | Off / Event / Direct Narration | Event |
| `escape_success` | Off / Event / Direct Narration | Direct Narration |

`settings/` needs SkyrimNet Beta 25 rc11 or later: raise `min_skyrimnet_version` in `manifest.json`.

## Code (`VRTEDD_Controller.psc`)

- `Setup()`: `RegisterForModEvent("DDI_DeviceEscapeAttempt", "OnDDIEscapeAttempt")`.
- Handler `Function OnDDIEscapeAttempt(Form akDevice, Form akKeyword, Bool abSuccess)`:
  - read the mode for the outcome; return on `Off`
  - name = `akDevice.GetName()`, fallback "restraints"
  - failed: "<Player> tried to get free of the <device> and failed. It is still locked on."
  - success: "<Player> worked free of the <device>."
  - `Event` → `RegisterPersistentEvent(text, player, None)`; `Direct Narration` → `DirectNarration(text, player, None)` (both compared case-insensitively)
- No DLL change.

## Open point

With DD SN AddOn installed, a successful escape also gets the AddOn's agentless `DeviceOff` line. Not installed in the CSVO profile, so no duplicate there. Suppressing it needs a DLL native (`NoteEscape(actor, renderedFid)`) that folds the next removal of that device, like the struggle path does. Proposed as a follow-up, not part of this change.

## Steps

1. Branch `feature/escape-attempt-narration`.
2. Settings YAML, handler, manifest version 1.2.1 and min SkyrimNet version.
3. Compile `VRTEDD_Controller.psc`, anonymize the `.pex`.
4. Package `dist/SkyrimNet_Devious_Awareness_Base_V1.2.1.zip`; add as a new MO2 mod for testing.
5. Test in game: fail and succeed a struggle with each mode.
