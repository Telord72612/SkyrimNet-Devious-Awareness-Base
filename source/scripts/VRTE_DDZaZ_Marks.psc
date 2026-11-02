Scriptname VRTE_DDZaZ_Marks Hidden
; =============================================================================
;  SkyrimNet Devious Awareness Base - THE SKIN MARKS' HANDS (build 1.2.9, 2026-10-31).
;
;  The user (10-29): "Skin mark under the cuff/choker, with the opacity depending on the lenght the device was worn.
;  Healing, so that once a device is removed, the lasting effect can brought shorter by a healing spell, including the
;  skin mark too." The DLL (VRTE_DDZaZ.dll, WornDevices.cpp "THE SKIN MARKS") decides EVERYTHING - which site, which
;  texture, which alpha, when. This script only runs RaceMenu's NiOverride natives for it, because RaceMenu VR has no C++
;  overlay interface (SimpleBleedoutKO's report 2026-10-26 §2.3). Same pattern as VRTE_DDZaZ_Equip: Ints across the VM
;  boundary, resolved here.
;
;  THE PROTOCOL (SBKO report §2.2 / §2.4 - VR-proven by SimpleBleedoutKO's test 2, 2026-10-24):
;    * AddOverlays ONCE per NPC (only when she has none) + ONE QueueNiNodeUpdate (face slots attach at the next head
;      refresh, bImmediateFace=0) - from Papyrus, never from an SKSE task (KB: the task lock <-> RaceMenu freeze).
;    * the texture (key 9) is written ONCE per mark life - the expensive write; afterwards only the look: key 8 (alpha).
;    * a slot is OURS when its key-9 path ends with our texture's FILE NAME (each site's file name is unique in its band);
;      FREE when it has no key 9, or SKEE's default.dds, or SlaveTats' blank.dds (Dirt and Blood's rule). Never another
;      mod's slot: no free slot = nothing painted, the DLL is told.
;    * clear: SKEE's default.dds first (a Remove alone does not revert the shader), then every key we set.
;    * the alpha and the clear act on EVERY slot of the band that holds our texture - a duplicate (two calls that both
;      missed it) is repaired, never left behind.
;    * never RemoveOverlays, never ApplyNodeOverrides. Every write persist = true (SKEE's co-save keeps it).
;  Look C (the user, 10-24: "C is final"): matte - key 0 = 0, key 1 = 1.0, key 2 = 0.0, key 3 = 0.0 - tint (key 7) and
;  alpha (key 8) as given.
;
;  SITES and their BANDS (the slot plan of SBKO report §2.5 - first free slot inside the band, never outside it):
;    1 neck, 2 left lip corner, 3 right lip corner   Face [Ovl13] - [Ovl15]
;    4 left upper arm, 5 right upper arm             Body [Ovl6]  - [Ovl7]
;    6 wrists                                        Hands [Ovl4] - [Ovl5]
;    7 ankles                                        Feet [Ovl4]  - [Ovl5]
;  ★ Review fixes (same day): she can lose her 3D during a call - the DLL is then told "wait" (-1), never "nothing there"
;    (which made it forget a mark still on her skin); the matcher compares the FILE NAME (a path handed back in another
;    form no longer reads as "lost"); alpha / clear reach every copy in the band.
;  ⚠ Caprica: a computed Bool passed as a call argument goes into a NAMED local first (KB "Caprica reuses a temp").
;  ⚠ Compiled against RaceMenu's own NiOverride.psc (a compile-only copy; RaceMenu ships and owns its scripts).
; =============================================================================

; -----------------------------------------------------------------------------
;  FOR ANY CALLER (the ddabf test, another mod). Each returns False / "" when she is not there, has no 3D, or the
;  site has no band on this install. The texture string is the exact path the DLL writes (VRTEDD_DebugMarks "tex=").
; -----------------------------------------------------------------------------

; Paint the mark (or find it again): a slot in the site's band that already holds asTex (the whole band is searched
; first - the look then goes on every copy), or else the first FREE one. The texture is written only on a fresh slot;
; then the look (matte, tint, alpha). False = no free slot (logged) - never another mod's slot.
Bool Function SetMark(Actor akNpc, Int aiSite, String asTex, Float afAlpha, Int aiTint) Global
	Int slot = PaintIdx(akNpc, aiSite, asTex, afAlpha, aiTint)
	if slot == -1
		VRTE_DDZaZ_Native.LogLine("[MARKS] SetMark: no free " + AreaOf(aiSite) + " overlay slot in its band for site " + aiSite + " - nothing painted, no slot taken from another mod")
	EndIf
	return slot >= 0
EndFunction

; Every slot of the band holding asTex -> key 8 (the alpha) only, the cheap write. False = it is not on her skin (or no 3D).
Bool Function SetMarkAlpha(Actor akNpc, Int aiSite, String asTex, Float afAlpha) Global
	return AlphaIdx(akNpc, aiSite, asTex, afAlpha) > 0
EndFunction

; Every slot of the band holding asTex -> SKEE's default.dds, then every key we set is removed (SKEE's co-save forgets
; it). False = nothing of ours was on her skin (or no 3D).
Bool Function ClearMark(Actor akNpc, Int aiSite, String asTex) Global
	return ClearIdx(akNpc, aiSite, asTex) > 0
EndFunction

; The (first) node holding asTex ("Face [Ovl13]"), "" = none. Reads SKEE's records only (works without 3D) - for the
; test: the mark is on her SKIN, not only in the DLL's records.
String Function MarkSlot(Actor akNpc, Int aiSite, String asTex) Global
	if akNpc == None
		return ""
	EndIf
	Bool bFemale = IsFemale(akNpc)
	Int slot = SlotHolding(akNpc, bFemale, aiSite, asTex)
	if slot < 0
		return ""
	EndIf
	return AreaOf(aiSite) + " [Ovl" + slot + "]"
EndFunction

; What RaceMenu holds on key 9 of that node ("" = nothing) - for the test: THIS slot really lost our texture.
String Function NodeTexture(Actor akNpc, String asNode) Global
	if akNpc == None || asNode == ""
		return ""
	EndIf
	Bool bFemale = IsFemale(akNpc)
	if !NiOverride.HasNodeOverride(akNpc, bFemale, asNode, 9, 0)
		return ""
	EndIf
	return NiOverride.GetNodeOverrideString(akNpc, bFemale, asNode, 9, 0)
EndFunction

; ★ 1.2.9b (the look test): what RaceMenu holds on key 8 (the alpha) of that node; -1.0 = nothing stored.
Float Function NodeAlpha(Actor akNpc, String asNode) Global
	if akNpc == None || asNode == ""
		return -1.0
	EndIf
	Bool bFemale = IsFemale(akNpc)
	if !NiOverride.HasNodeOverride(akNpc, bFemale, asNode, 8, -1)
		return -1.0
	EndIf
	return NiOverride.GetNodeOverrideFloat(akNpc, bFemale, asNode, 8, -1)
EndFunction

; The file name at the end of a path ("\" or "/" both count) - how a slot is recognised as ours.
String Function FileOf(String asPath) Global
	Int i = StringUtil.GetLength(asPath) - 1
	String c = ""
	while i >= 0
		c = StringUtil.GetNthChar(asPath, i)
		if c == "\\" || c == "/"
			return StringUtil.Substring(asPath, i + 1)
		EndIf
		i -= 1
	EndWhile
	return asPath
EndFunction

; -----------------------------------------------------------------------------
;  THE DLL'S ENTRY (WornDevices.cpp MarksPoll): ONE call per actor with all her due marks, run here in order on one
;  stack - so two marks of hers never race for the same free slot. asOps = "op|site|stage|alpha|texture" records joined
;  by ";" - op 1 paint (SetMark), 2 alpha only (SetMarkAlpha), 3 clear (ClearMark). Each op is answered with
;  VRTE_DDZaZ_Native.NoteMarkResult (1 on her skin · 2 cleared · 3 nothing to clear · 0 no free slot · -1 no 3D, wait ·
;  -3 no slot holds its texture · -4 no such band), and the end of the call with site 0.
;  ⚠ Her 3D is re-checked right before EVERY op (the helper itself checks it again) - losing her 3D mid-call is a "wait",
;    never a "nothing there" (review fix 1a: that made the DLL forget a mark that stays on her skin for ever).
; -----------------------------------------------------------------------------
Function Apply(Int aiActorId, Int aiTint, String asOps) Global
	Actor akNpc = Game.GetFormEx(aiActorId) as Actor
	String[] ops = StringUtil.Split(asOps, ";")
	String[] f
	Int i = 0
	Int op = 0
	Int site = 0
	Int stage = 0
	Float alpha = 0.0
	String tex = ""
	Int r = 0
	Int slot = 0
	Int cnt = 0
	String node = ""
	Bool ready = False
	while i < ops.Length
		f = StringUtil.Split(ops[i], "|")
		if f.Length >= 5
			op = f[0] as Int
			site = f[1] as Int
			stage = f[2] as Int
			alpha = f[3] as Float
			tex = f[4]
			node = ""
			ready = False
			if akNpc != None
				ready = akNpc.Is3DLoaded() && !akNpc.IsDead()
			EndIf
			if !ready
				r = -1
			elseif op == 1
				slot = PaintIdx(akNpc, site, tex, alpha, aiTint)
				if slot >= 0
					r = 1
					node = AreaOf(site) + " [Ovl" + slot + "]"
				elseif slot == -1
					r = 0
				elseif slot == -2
					r = -4
				else
					r = -1
				EndIf
			elseif op == 2
				cnt = AlphaIdx(akNpc, site, tex, alpha)
				if cnt == -3
					r = -1
				elseif cnt > 0
					r = 1
					node = MarkSlot(akNpc, site, tex)
				else
					r = -3
				EndIf
			elseif op == 3
				cnt = ClearIdx(akNpc, site, tex)
				if cnt == -3
					r = -1
				elseif cnt > 0
					r = 2
				else
					r = 3
				EndIf
			else
				r = -9
			EndIf
			VRTE_DDZaZ_Native.NoteMarkResult(aiActorId, site, stage, alpha, r, node)
		EndIf
		i += 1
	EndWhile
	VRTE_DDZaZ_Native.NoteMarkResult(aiActorId, 0, 0, 0.0, 0, "")      ; her call is done
EndFunction

; -----------------------------------------------------------------------------
;  THE WORK
; -----------------------------------------------------------------------------

; Paint on a slot: >= 0 = the slot index, -1 = no free slot in the band, -2 = no such band on this install, -3 = she is
; not there or has no 3D (also after the 1-s wait of a first-time NPC).
Int Function PaintIdx(Actor akNpc, Int aiSite, String asTex, Float afAlpha, Int aiTint) Global
	if akNpc == None || !akNpc.Is3DLoaded()
		return -3
	EndIf
	String area = AreaOf(aiSite)
	if area == "" || BandFirst(aiSite) >= AreaCount(area)
		return -2
	EndIf
	Bool bFemale = IsFemale(akNpc)
	if !NiOverride.HasOverlays(akNpc)
		NiOverride.AddOverlays(akNpc)                  ; once per NPC - RaceMenu builds her overlay shapes
		akNpc.QueueNiNodeUpdate()                      ; once - bImmediateFace=0: the face slots attach at the next head refresh
		Utility.Wait(1.0)                              ; SBKO test 2's own order (VR-proven)
		VRTE_DDZaZ_Native.LogLine("[MARKS] " + akNpc.GetDisplayName() + " had no RaceMenu overlays - AddOverlays + one QueueNiNodeUpdate (once per NPC)")
		if !akNpc.Is3DLoaded()
			return -3                                  ; she unloaded during the wait - the DLL waits for her
		EndIf
	EndIf
	; the WHOLE band first: already on her skin (once, or twice after a race) -> the look on every copy, no new slot
	Int slot = SlotHolding(akNpc, bFemale, aiSite, asTex)
	if slot >= 0
		OnEveryCopy(akNpc, bFemale, aiSite, asTex, 3, afAlpha, aiTint)
		return slot
	EndIf
	slot = FreeSlot(akNpc, bFemale, aiSite)
	if slot < 0
		return -1
	EndIf
	String node = area + " [Ovl" + slot + "]"
	NiOverride.AddNodeOverrideString(akNpc, bFemale, node, 9, 0, asTex, true)     ; the texture: the ONE expensive write
	Look(akNpc, bFemale, node, afAlpha, aiTint)
	return slot
EndFunction

; Every copy -> key 8. -3 = no actor / no 3D, else how many slots were written (0 = it is not on her skin).
Int Function AlphaIdx(Actor akNpc, Int aiSite, String asTex, Float afAlpha) Global
	if akNpc == None || !akNpc.Is3DLoaded()
		return -3
	EndIf
	Bool bFemale = IsFemale(akNpc)
	return OnEveryCopy(akNpc, bFemale, aiSite, asTex, 1, afAlpha, 0)
EndFunction

; Every copy -> cleared. -3 = no actor / no 3D, else how many slots were cleared (0 = nothing of ours was there).
Int Function ClearIdx(Actor akNpc, Int aiSite, String asTex) Global
	if akNpc == None || !akNpc.Is3DLoaded()
		return -3
	EndIf
	Bool bFemale = IsFemale(akNpc)
	return OnEveryCopy(akNpc, bFemale, aiSite, asTex, 2, 0.0, 0)
EndFunction

; Do aiDo on EVERY slot of the site's band whose key-9 path is our texture: 1 = alpha (key 8) · 2 = clear · 3 = the whole
; look (keys 0/1/2/3/7/8). Returns how many slots it touched.
Int Function OnEveryCopy(Actor akNpc, Bool abFemale, Int aiSite, String asTex, Int aiDo, Float afAlpha, Int aiTint) Global
	String area = AreaOf(aiSite)
	if area == ""
		return 0
	EndIf
	Int last = BandLast(aiSite)
	Int n = AreaCount(area)
	if last > n - 1
		last = n - 1
	EndIf
	String want = FileOf(asTex)
	Int i = BandFirst(aiSite)
	Int count = 0
	String node = ""
	String path = ""
	while i <= last
		node = area + " [Ovl" + i + "]"
		if NiOverride.HasNodeOverride(akNpc, abFemale, node, 9, 0)
			path = NiOverride.GetNodeOverrideString(akNpc, abFemale, node, 9, 0)
			if want != "" && FileOf(path) == want
				if aiDo == 1
					NiOverride.AddNodeOverrideFloat(akNpc, abFemale, node, 8, -1, afAlpha, true)
				elseif aiDo == 2
					ClearNode(akNpc, abFemale, node)
				else
					Look(akNpc, abFemale, node, afAlpha, aiTint)
				EndIf
				count += 1
			EndIf
		EndIf
		i += 1
	EndWhile
	return count
EndFunction

; The look C keys on one slot (matte, tint, alpha).
Function Look(Actor akNpc, Bool abFemale, String asNode, Float afAlpha, Int aiTint) Global
	NiOverride.AddNodeOverrideInt(akNpc, abFemale, asNode, 0, -1, 0, true)               ; emissive colour off
	NiOverride.AddNodeOverrideFloat(akNpc, abFemale, asNode, 1, -1, 1.0, true)           ; emissive multiple
	NiOverride.AddNodeOverrideFloat(akNpc, abFemale, asNode, 2, -1, 0.0, true)           ; glossiness 0 = matte
	NiOverride.AddNodeOverrideFloat(akNpc, abFemale, asNode, 3, -1, 0.0, true)           ; specular 0 = matte
	NiOverride.AddNodeOverrideInt(akNpc, abFemale, asNode, 7, -1, aiTint, true)          ; tint (look C 0x5A6EC8)
	NiOverride.AddNodeOverrideFloat(akNpc, abFemale, asNode, 8, -1, afAlpha, true)       ; alpha (look C 0.50 x her strength)
EndFunction

; Clear ONE slot: SKEE's default.dds first, then every key we set.
Function ClearNode(Actor akNpc, Bool abFemale, String asNode) Global
	NiOverride.AddNodeOverrideString(akNpc, abFemale, asNode, 9, 0, "actors\\character\\overlays\\default.dds", true)
	NiOverride.RemoveNodeOverride(akNpc, abFemale, asNode, 9, 0)
	NiOverride.RemoveNodeOverride(akNpc, abFemale, asNode, 0, -1)
	NiOverride.RemoveNodeOverride(akNpc, abFemale, asNode, 1, -1)
	NiOverride.RemoveNodeOverride(akNpc, abFemale, asNode, 2, -1)
	NiOverride.RemoveNodeOverride(akNpc, abFemale, asNode, 3, -1)
	NiOverride.RemoveNodeOverride(akNpc, abFemale, asNode, 7, -1)
	NiOverride.RemoveNodeOverride(akNpc, abFemale, asNode, 8, -1)
EndFunction

; The first slot of the site's band (the WHOLE band) whose key-9 path is our texture (its file name), -1 = none.
Int Function SlotHolding(Actor akNpc, Bool abFemale, Int aiSite, String asTex) Global
	String area = AreaOf(aiSite)
	if area == ""
		return -1
	EndIf
	Int last = BandLast(aiSite)
	Int n = AreaCount(area)
	if last > n - 1
		last = n - 1
	EndIf
	String want = FileOf(asTex)
	if want == ""
		return -1
	EndIf
	Int i = BandFirst(aiSite)
	String node = ""
	String path = ""
	while i <= last
		node = area + " [Ovl" + i + "]"
		if NiOverride.HasNodeOverride(akNpc, abFemale, node, 9, 0)
			path = NiOverride.GetNodeOverrideString(akNpc, abFemale, node, 9, 0)
			if FileOf(path) == want
				return i
			EndIf
		EndIf
		i += 1
	EndWhile
	return -1
EndFunction

; The first FREE slot in the site's band, -1 = none (free = no key 9, or SKEE's default.dds, or SlaveTats' blank.dds).
Int Function FreeSlot(Actor akNpc, Bool abFemale, Int aiSite) Global
	String area = AreaOf(aiSite)
	Int last = BandLast(aiSite)
	Int n = AreaCount(area)
	if last > n - 1
		last = n - 1
	EndIf
	Int i = BandFirst(aiSite)
	String node = ""
	String path = ""
	while i <= last
		node = area + " [Ovl" + i + "]"
		if !NiOverride.HasNodeOverride(akNpc, abFemale, node, 9, 0)
			return i
		EndIf
		path = NiOverride.GetNodeOverrideString(akNpc, abFemale, node, 9, 0)
		if path == "" || FileOf(path) == "default.dds" || FileOf(path) == "blank.dds"
			return i
		EndIf
		i += 1
	EndWhile
	return -1
EndFunction

Bool Function IsFemale(Actor akNpc) Global
	ActorBase base = akNpc.GetLeveledActorBase()
	Bool bFemale = False
	if base
		bFemale = base.GetSex() == 1
	EndIf
	return bFemale
EndFunction

String Function AreaOf(Int aiSite) Global
	if aiSite >= 1 && aiSite <= 3
		return "Face"
	elseif aiSite == 4 || aiSite == 5
		return "Body"
	elseif aiSite == 6
		return "Hands"
	elseif aiSite == 7
		return "Feet"
	EndIf
	return ""
EndFunction

Int Function BandFirst(Int aiSite) Global
	if aiSite >= 1 && aiSite <= 3
		return 13
	elseif aiSite == 4 || aiSite == 5
		return 6
	elseif aiSite == 6 || aiSite == 7
		return 4
	EndIf
	return 999
EndFunction

Int Function BandLast(Int aiSite) Global
	if aiSite >= 1 && aiSite <= 3
		return 15
	elseif aiSite == 4 || aiSite == 5
		return 7
	elseif aiSite == 6 || aiSite == 7
		return 5
	EndIf
	return -1
EndFunction

; How many overlay slots this RaceMenu has in that area (skeevr.ini here: Body 10, Hands 6, Feet 6, Face 20).
Int Function AreaCount(String asArea) Global
	if asArea == "Face"
		return NiOverride.GetNumFaceOverlays()
	elseif asArea == "Body"
		return NiOverride.GetNumBodyOverlays()
	elseif asArea == "Hands"
		return NiOverride.GetNumHandOverlays()
	elseif asArea == "Feet"
		return NiOverride.GetNumFeetOverlays()
	EndIf
	return 0
EndFunction
