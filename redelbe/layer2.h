#ifndef __LAYER2_H__
#define __LAYER2_H__

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include "rdbemu.h"
#include "debug.h"

struct VirtualRdbEntry;

enum Layer2ModType
{
	MOD_TYPE_COSTUME,
	MOD_TYPE_HAIR,
	MOD_TYPE_STAGE,
	MOD_TYPE_EXTRA,
	MOD_TYPE_FACE,
};

struct Layer2ExtraDef
{
	std::string section;
	std::string slot_name;
	std::string category;
	std::string label;
	uint32_t chara_owner;
	uint32_t slot_extra;
	uint32_t work_extra;

	Layer2ExtraDef() : chara_owner(0), slot_extra(0), work_extra(0) {}
};

struct Layer2Mod
{
	int type;
	
	std::string name;
	std::string friendly_name;
	uint32_t chara_owner; // Unused for stage
	
	uint32_t slot_costume; // Mandatory (in costume) Ignored for hair
	uint32_t work_costume; // Mandatory (in costume) Ignored for hair.  If not in ini, it is assigned same value as slot_costume.
	
	uint32_t slot_face; // Can be 0
	uint32_t work_face; // Can be 0
	
	uint32_t slot_hair; // Mandatory (in hair) Can be 0 otherwise
	uint32_t work_hair; // Mandatory (in hair) Can be 0 otherwise. If not in ini, it is assigned same value as slot_hair.
	
	uint32_t slot_stage;  // Mandatory in stage mod, ignored for rest.
	uint32_t work_stage; // Mandatory in stage mod, ignored for rest		

	uint32_t slot_extra; // First extra/accessory slot hash (legacy/single-entry mirror)
	uint32_t work_extra; // First resolved extra work/private hash
	std::string slot_costume_name;
	std::string slot_hair_name;
	std::string slot_face_name;
	std::string slot_stage_name;
	std::string slot_extra_name;
	std::vector<Layer2ExtraDef> extra_defs; // All [Extra] / [Extra1..N] / [Accessory*] definitions
	
	bool is_random; // Only meaningful for random costumes
	bool is_transform; // Only meaningful for random costumes
	
	uint32_t default_hair; // Optional. Can only be used by costumes.
	Layer2Mod *default_hair_mod; // Optional. Can only be used by costumes.
	std::string default_hair_mod_name; // This is temporal for default_hair_mod, until default_hair_mod can be resolved.
	
	uint32_t default_glasses; // Optional. Can only be used by costumes.
	bool has_default_glasses; // This is to discriminate the case of default_glasses being set to no glasses, in that case default_glasses would be 0
	
	bool disable_npc; // Optional. Can only be used by stages
	uint32_t bgm; // Optional. Can only be used by stages.
	bool live_disabled; // Runtime toggle via REDELBE\enabled_mods.ini
	
	Layer2Mod(const std::string &mod_name) : name(mod_name)
	{
		type = MOD_TYPE_COSTUME;
		
		size_t pos = mod_name.rfind('/');
		friendly_name = (pos == std::string::npos) ? mod_name : mod_name.substr(pos+1);
				
		chara_owner = 0;
		slot_costume = work_costume = 0;
		slot_face = work_face = 0;
		slot_hair = work_hair = 0;
		slot_stage = work_stage = 0;
		slot_extra = work_extra = 0;
		
		is_random = is_transform = false;
		
		default_hair = 0;
		default_hair_mod = nullptr;
		
		default_glasses = 0;
		has_default_glasses = false;
		
		disable_npc = false;
		bgm = 0;
		live_disabled = false;
	}
	
	std::unordered_map<uint32_t, VirtualRdbEntry> *character_files;
	std::unordered_map<uint32_t, VirtualRdbEntry> *material_files;
	std::unordered_map<uint32_t, VirtualRdbEntry> *kids_files;
	std::unordered_map<uint32_t, VirtualRdbEntry> *field4_files;
	std::unordered_map<uint32_t, VirtualRdbEntry> *rrp_files;
};

struct Layer2HairSlot
{
	std::vector<Layer2Mod *> mods;
	int mod_index;
	
	Layer2HairSlot()
	{
		mod_index = -1;
	}
	
	inline bool Advance()
	{
		if (mods.size() == 0)
			return false;
		
		int n = (int)mods.size();
		for (int step = 0; step <= n; step++)
		{
			mod_index++;
			if (mod_index >= n)
			{
				mod_index = -1;
				return true;
			}
			if (mods[mod_index] && !mods[mod_index]->live_disabled)
				return true;
		}
		mod_index = -1;
		return false;
	}
	
	inline bool Rewind()
	{
		if (mods.size() == 0)
			return false;
		
		int n = (int)mods.size();
		for (int step = 0; step <= n; step++)
		{
			mod_index--;
			if (mod_index < -1)
			{
				mod_index = n - 1;
				if (mod_index >= 0 && mods[mod_index] && !mods[mod_index]->live_disabled)
					return true;
				continue;
			}
			if (mod_index == -1)
				return true;
			if (mods[mod_index] && !mods[mod_index]->live_disabled)
				return true;
		}
		mod_index = -1;
		return false;
	}
	
	inline bool Advance(bool direction_up)
	{
		if (direction_up)
			return Advance();
		
		return Rewind();
	}
	
	inline bool operator==(const Layer2HairSlot &rhs) const
	{
		return mod_index == rhs.mod_index && mods == rhs.mods;
	}
};

inline std::string TitleCaseWords(const std::string &raw)
{
	std::string out;
	out.reserve(raw.size());
	bool new_word = true;
	for (unsigned char ch : raw)
	{
		if (ch == ' ' || ch == '\t' || ch == '_' || ch == '-')
		{
			if (!out.empty() && out.back() != ' ')
				out.push_back(' ');
			new_word = true;
			continue;
		}
		if (new_word)
		{
			out.push_back((char)std::toupper(ch));
			new_word = false;
		}
		else
		{
			out.push_back((char)std::tolower(ch));
		}
	}
	while (!out.empty() && out.back() == ' ')
		out.pop_back();
	return out;
}

inline std::string NormalizeExtraCategory(const std::string &raw_cat, const std::string &section_name, const std::string &slot_name)
{
	std::string trimmed = raw_cat;
	size_t s = 0, e = trimmed.size();
	while (s < e && (trimmed[s] == ' ' || trimmed[s] == '\t' || trimmed[s] == '"')) s++;
	while (e > s && (trimmed[e - 1] == ' ' || trimmed[e - 1] == '\t' || trimmed[e - 1] == '"')) e--;
	trimmed = trimmed.substr(s, e - s);
	if (!trimmed.empty())
		return TitleCaseWords(trimmed);

	std::string slot_up;
	slot_up.reserve(slot_name.size());
	for (unsigned char ch : slot_name) slot_up.push_back((char)std::toupper(ch));
	if (slot_up.find("_HEAD_") != std::string::npos) return "Head";
	if (slot_up.find("_HIPS_") != std::string::npos || slot_up.find("_HIP_") != std::string::npos || slot_up.find("_TAIL_") != std::string::npos) return "Hips";
	if (slot_up.find("_ARMS_") != std::string::npos || slot_up.find("_ARM_") != std::string::npos) return "Arms";
	if (slot_up.find("_LEGS_") != std::string::npos || slot_up.find("_LEG_") != std::string::npos) return "Legs";

	std::string sec_lc;
	sec_lc.reserve(section_name.size());
	for (unsigned char ch : section_name) sec_lc.push_back((char)std::tolower(ch));
	if (sec_lc == "extra" || sec_lc == "accessory" || sec_lc.empty())
		return "Extra";

	size_t pfx_len = 0;
	if (sec_lc.size() > 5 && sec_lc.substr(0, 5) == "extra") pfx_len = 5;
	else if (sec_lc.size() > 9 && sec_lc.substr(0, 9) == "accessory") pfx_len = 9;
	if (pfx_len > 0)
	{
		std::string rest = sec_lc.substr(pfx_len);
		if (!rest.empty() && (rest[0] == '_' || rest[0] == '-'))
			rest = rest.substr(1);
		bool all_digits = !rest.empty();
		for (char c : rest)
		{
			if (c < '0' || c > '9') { all_digits = false; break; }
		}
		if (all_digits)
			return ((pfx_len == 5) ? "Extra" : "Accessory") + rest;
		if (!rest.empty())
			return TitleCaseWords(rest);
	}
	return TitleCaseWords(section_name);
}

inline std::pair<int, int> ExtraCategorySortKey(const std::string &cat)
{
	std::string lc;
	lc.reserve(cat.size());
	for (unsigned char ch : cat) lc.push_back((char)std::tolower(ch));
	if (lc == "head") return { 0, 0 };
	if (lc == "hips") return { 1, 0 };
	if (lc == "arms") return { 2, 0 };
	if (lc == "legs") return { 3, 0 };
	if (lc == "extra") return { 4, 0 };
	if (lc.size() > 5 && lc.substr(0, 5) == "extra")
	{
		bool digits = true;
		int num = 0;
		for (size_t i = 5; i < lc.size(); i++)
		{
			if (lc[i] < '0' || lc[i] > '9') { digits = false; break; }
			num = num * 10 + (lc[i] - '0');
		}
		if (digits) return { 5, num };
	}
	if (lc == "accessory") return { 6, 0 };
	if (lc.size() > 9 && lc.substr(0, 9) == "accessory")
	{
		bool digits = true;
		int num = 0;
		for (size_t i = 9; i < lc.size(); i++)
		{
			if (lc[i] < '0' || lc[i] > '9') { digits = false; break; }
			num = num * 10 + (lc[i] - '0');
		}
		if (digits) return { 7, num };
	}
	return { 100, 0 };
}

struct Layer2ExtraItem
{
	Layer2Mod *mod;
	uint32_t slot_extra;
	uint32_t work_extra;
	std::string category;
	std::string label;

	Layer2ExtraItem() : mod(nullptr), slot_extra(0), work_extra(0) {}
};

struct Layer2ExtraState
{
	std::vector<Layer2ExtraItem> items;
	std::vector<bool> enabled;
	std::vector<std::string> categories;
	std::vector<int> cat_cursors;
	int cat_cursor;

	Layer2ExtraState() : cat_cursor(0)
	{
	}

	inline void RebuildCategories()
	{
		std::string cur_cat_name = (cat_cursor >= 0 && cat_cursor < (int)categories.size()) ? categories[cat_cursor] : std::string();
		std::unordered_map<std::string, int> saved_item_cursors;
		for (size_t c = 0; c < categories.size() && c < cat_cursors.size(); c++)
			saved_item_cursors[categories[c]] = cat_cursors[c];

		categories.clear();
		for (const auto &it : items)
		{
			if (it.mod && it.mod->live_disabled)
				continue;
			const std::string &cat = it.category.empty() ? std::string("Extra") : it.category;
			if (std::find(categories.begin(), categories.end(), cat) == categories.end())
				categories.push_back(cat);
		}
		std::sort(categories.begin(), categories.end(), [](const std::string &a, const std::string &b) {
			auto ka = ExtraCategorySortKey(a);
			auto kb = ExtraCategorySortKey(b);
			if (ka != kb) return ka < kb;
			return a < b;
		});

		cat_cursors.assign(categories.size(), 0);
		cat_cursor = 0;
		for (size_t c = 0; c < categories.size(); c++)
		{
			if (!cur_cat_name.empty() && categories[c] == cur_cat_name)
				cat_cursor = (int)c;
			auto it = saved_item_cursors.find(categories[c]);
			if (it != saved_item_cursors.end())
				cat_cursors[c] = it->second;
		}
	}

	inline std::vector<int> CategoryIndices(int cidx) const
	{
		std::vector<int> out;
		if (cidx < 0 || cidx >= (int)categories.size())
			return out;
		const std::string &target = categories[cidx];
		for (int i = 0; i < (int)items.size(); i++)
		{
			if (items[i].mod && items[i].mod->live_disabled)
				continue;
			const std::string &cat = items[i].category.empty() ? std::string("Extra") : items[i].category;
			if (cat == target)
				out.push_back(i);
		}
		return out;
	}

	inline void SyncSize()
	{
		if (enabled.size() != items.size())
			enabled.resize(items.size(), false);
		RebuildCategories();
		if (categories.empty())
		{
			cat_cursor = 0;
			return;
		}
		if (cat_cursor < 0 || cat_cursor >= (int)categories.size())
			cat_cursor = 0;
		for (int c = 0; c < (int)categories.size(); c++)
		{
			std::vector<int> idxs = CategoryIndices(c);
			if (idxs.empty() || cat_cursors[c] < 0 || cat_cursors[c] >= (int)idxs.size())
				cat_cursors[c] = 0;
		}
	}

	inline bool SetCategoryByName(const std::string &cat_name)
	{
		SyncSize();
		std::string want_lc;
		want_lc.reserve(cat_name.size());
		for (unsigned char ch : cat_name) want_lc.push_back((char)std::tolower(ch));
		for (int c = 0; c < (int)categories.size(); c++)
		{
			std::string clc;
			clc.reserve(categories[c].size());
			for (unsigned char ch : categories[c]) clc.push_back((char)std::tolower(ch));
			if (clc == want_lc)
			{
				cat_cursor = c;
				return true;
			}
		}
		return false;
	}

	inline bool NextCategory(bool forward = true)
	{
		SyncSize();
		if (categories.size() <= 1)
			return false;
		int nc = (int)categories.size();
		cat_cursor = forward ? ((cat_cursor + 1) % nc) : ((cat_cursor - 1 + nc) % nc);
		return true;
	}

	inline bool Cycle(bool forward = true)
	{
		if (items.empty())
			return false;
		SyncSize();
		std::vector<int> idxs = CategoryIndices(cat_cursor);
		if (idxs.empty())
			return false;

		int n = (int)idxs.size();
		int active_single = -1;
		int active_count = 0;
		for (int p = 0; p < n; p++)
		{
			if (enabled[idxs[p]])
			{
				active_single = p;
				active_count++;
			}
		}

		int cur = (active_count == 1) ? active_single : (active_count == 0 ? -1 : cat_cursors[cat_cursor]);
		int next = forward ? (cur + 1) : (cur - 1);
		if (next >= n)
			next = -1;
		else if (next < -1)
			next = n - 1;

		for (int idx : idxs)
			enabled[idx] = false;

		if (next >= 0)
		{
			enabled[idxs[next]] = true;
			cat_cursors[cat_cursor] = next;
		}
		return true;
	}

	inline bool NextFocus(bool forward = true)
	{
		if (items.empty())
			return false;
		SyncSize();
		std::vector<int> idxs = CategoryIndices(cat_cursor);
		if (idxs.empty())
			return false;
		int n = (int)idxs.size();
		cat_cursors[cat_cursor] = forward ? ((cat_cursors[cat_cursor] + 1) % n) : ((cat_cursors[cat_cursor] - 1 + n) % n);
		return true;
	}

	inline bool ToggleFocused()
	{
		if (items.empty())
			return false;
		SyncSize();
		std::vector<int> idxs = CategoryIndices(cat_cursor);
		if (idxs.empty())
			return false;
		int gidx = idxs[cat_cursors[cat_cursor]];
		enabled[gidx] = !enabled[gidx];
		return true;
	}

	inline bool ClearCategory()
	{
		if (items.empty())
			return false;
		SyncSize();
		std::vector<int> idxs = CategoryIndices(cat_cursor);
		bool any = false;
		for (int idx : idxs)
		{
			if (enabled[idx])
			{
				any = true;
				enabled[idx] = false;
			}
		}
		return any;
	}

	inline bool ClearAll()
	{
		if (items.empty())
			return false;
		if (enabled.size() < items.size())
			enabled.resize(items.size(), false);
		bool any = false;
		for (size_t i = 0; i < enabled.size(); i++)
		{
			if (enabled[i])
			{
				any = true;
				enabled[i] = false;
			}
		}
		return any;
	}

	inline std::vector<uint32_t> GetActiveWorkHashes() const
	{
		std::vector<uint32_t> out;
		for (size_t i = 0; i < items.size() && i < enabled.size(); i++)
		{
			if (!enabled[i] || (items[i].mod && items[i].mod->live_disabled))
				continue;
			// Full Face slot replacements (type = face) override work_face directly rather than attaching as companions.
			if (items[i].category == "Face" && items[i].mod && items[i].mod->slot_face == items[i].slot_extra)
				continue;
			uint32_t w = items[i].work_extra;
			if (w != 0 && std::find(out.begin(), out.end(), w) == out.end())
				out.push_back(w);
		}
		return out;
	}

	inline uint32_t GetActiveFaceOverride(uint32_t current_face) const
	{
		for (size_t i = 0; i < items.size() && i < enabled.size(); i++)
		{
			if (enabled[i] && !(items[i].mod && items[i].mod->live_disabled) &&
				items[i].category == "Face" && items[i].work_extra != 0 &&
				(items[i].slot_extra == current_face || (items[i].mod && items[i].mod->slot_face == current_face)))
			{
				return items[i].work_extra;
			}
		}
		return 0;
	}

	inline std::vector<Layer2Mod *> GetActiveMods() const
	{
		std::vector<Layer2Mod *> out;
		for (size_t i = 0; i < items.size() && i < enabled.size(); i++)
		{
			Layer2Mod *m = items[i].mod;
			if (enabled[i] && m && !m->live_disabled && std::find(out.begin(), out.end(), m) == out.end())
				out.push_back(m);
		}
		return out;
	}

	inline std::string BuildSummaryText() const
	{
		if (items.empty())
			return "None";
		int nc = (int)categories.size();
		if (nc <= 0)
			return "Off";
		int safe_cc = (cat_cursor >= 0 && cat_cursor < nc) ? cat_cursor : 0;
		const std::string &cur_cat = categories[safe_cc];
		std::vector<int> idxs = CategoryIndices(safe_cc);
		if (idxs.empty())
			return "Off";

		int n = (int)idxs.size();
		int local_cur = (safe_cc < (int)cat_cursors.size() && cat_cursors[safe_cc] >= 0 && cat_cursors[safe_cc] < n) ? cat_cursors[safe_cc] : 0;
		std::vector<std::string> cur_active_names;
		for (int gidx : idxs)
		{
			if (gidx < (int)enabled.size() && enabled[gidx])
				cur_active_names.push_back(items[gidx].label);
		}

		std::string s;
		if (nc > 1)
		{
			s += "[" + cur_cat + " " + std::to_string(safe_cc + 1) + "/" + std::to_string(nc) + "] ";
		}
		else if (cur_cat != "Extra")
		{
			s += "[" + cur_cat + "] ";
		}

		if (cur_active_names.empty())
		{
			s += "Off";
		}
		else
		{
			for (size_t i = 0; i < cur_active_names.size(); i++)
			{
				if (i > 0)
					s += " + ";
				s += cur_active_names[i];
			}
		}

		if (n > 1)
		{
			int fgidx = idxs[local_cur];
			bool cur_on = (fgidx < (int)enabled.size()) && enabled[fgidx];
			s += " [#" + std::to_string(local_cur + 1) + "/" + std::to_string(n) + ": " + items[fgidx].label + (cur_on ? " (ON)" : " (OFF)") + "]";
		}

		if (nc > 1)
		{
			for (int c = 0; c < nc; c++)
			{
				if (c == safe_cc)
					continue;
				std::vector<int> oidxs = CategoryIndices(c);
				std::string o_names;
				for (int gidx : oidxs)
				{
					if (gidx < (int)enabled.size() && enabled[gidx])
					{
						if (!o_names.empty()) o_names += "+";
						o_names += items[gidx].label;
					}
				}
				if (!o_names.empty())
					s += " | " + categories[c] + ": " + o_names;
			}
		}
		return s;
	}
};

struct Layer2Slot
{
	uint32_t chara_owner;
	
	// Combination of costume/player-index must be unique for each Layer2slot
	// These two must never be written
	uint32_t costume; 
	uint32_t player_index;
	
	uint32_t current_face;
	uint32_t current_hair;
	uint32_t current_color;
	int current_hair_color;
	uint32_t chara_hash;
	
	std::vector<Layer2Mod *> mods;
	int mod_index; // -1 for vanilla	
	std::unordered_map<uint32_t, Layer2HairSlot *> hair_map;
	
	Layer2Slot(uint32_t owner, uint32_t slot, uint32_t index) : chara_owner(owner), costume(slot), player_index(index)
	{
		current_face = 0;
		current_hair = 0;
		current_color = 0;
		current_hair_color = -1;
		chara_hash = 0;
		mod_index = -1;
	}
	
	Layer2Mod *GetCurrentMod()
	{
		if (mod_index < 0 || mod_index >= (int)mods.size())
			return nullptr;
		if (mods[mod_index] && mods[mod_index]->live_disabled)
			return nullptr;
		return mods[mod_index];
	}
	
	Layer2Mod *GetCurrentHairMod() 
	{
		auto it = hair_map.find(current_hair);
		if (it == hair_map.end())
			return nullptr;
		
		Layer2HairSlot *hs = it->second;		
		if (hs->mod_index < 0 || hs->mod_index >= (int)hs->mods.size())
			return nullptr;
		if (hs->mods[hs->mod_index] && hs->mods[hs->mod_index]->live_disabled)
			return nullptr;
		return hs->mods[hs->mod_index];
	}
	
	bool SetCurrentHairMod(Layer2Mod *mod)
	{
		auto it = hair_map.find(current_hair);
		if (it == hair_map.end())
			return false;
		
		Layer2HairSlot *hs = it->second;
		
		if (!mod)
		{
			hs->mod_index = -1;
			return true;
		}		
		
		for (int i = 0; i < (int)hs->mods.size(); i++)
		{
			if (mod == hs->mods[i])
			{
				hs->mod_index = i;
				return true;
			}
		}
		
		return false;
	}
	
	inline bool Advance() // returns true if index changed
	{
		if (mods.size() == 0)
			return false;
		
		int n = (int)mods.size();
		for (int step = 0; step <= n; step++)
		{
			mod_index++;
			if (mod_index >= n)
			{
				mod_index = -1;
				return true;
			}
			if (mods[mod_index] && !mods[mod_index]->live_disabled)
				return true;
		}
		mod_index = -1;
		return false;
	}
	
	inline bool Rewind() // returns true if index changed
	{
		if (mods.size() == 0)
			return false;
		
		int n = (int)mods.size();
		for (int step = 0; step <= n; step++)
		{
			mod_index--;
			if (mod_index < -1)
			{
				mod_index = n - 1;
				if (mod_index >= 0 && mods[mod_index] && !mods[mod_index]->live_disabled)
					return true;
				continue;
			}
			if (mod_index == -1)
				return true;
			if (mods[mod_index] && !mods[mod_index]->live_disabled)
				return true;
		}
		mod_index = -1;
		return false;
	}
	
	inline bool Advance(bool direction_up)
	{
		if (direction_up)
			return Advance();
		
		return Rewind();
	}
	
	inline bool AdvanceHair() // returns true if index changed
	{
		Layer2Mod *current = GetCurrentHairMod();
		
		auto it = hair_map.find(current_hair);
		if (it == hair_map.end())
			return false;
		
		it->second->Advance();
		return (GetCurrentHairMod() != current);
	}
	
	inline bool RewindHair() // returns true if index changed
	{
		Layer2Mod *current = GetCurrentHairMod();
		
		auto it = hair_map.find(current_hair);
		if (it == hair_map.end())
			return false;
		
		it->second->Rewind();
		return (GetCurrentHairMod() != current);
	}
	
	inline bool AdvanceHair(bool direction_up)
	{
		if (direction_up)
			return AdvanceHair();
		
		return RewindHair();
	}
	
	inline uint32_t GetWorkCostume() 
	{
		if (mod_index >= 0 && mod_index < (int)mods.size() && mods[mod_index] && !mods[mod_index]->live_disabled)
		{
			return mods[mod_index]->work_costume;
		}
		
		return costume;			
	}
	
	inline uint32_t GetWorkFace() 
	{
		// For this, we are giving priority to hair mods over costume ones
		Layer2Mod *chm = GetCurrentHairMod();
		
		if (chm)
		{
			uint32_t face = chm->work_face;
			if (face != 0 && chm->slot_face == current_face)
				return face;
		}

		Layer2Mod *cm = GetCurrentMod();		
		if (cm)
		{
			uint32_t face = cm->work_face;
			if (face != 0 && cm->slot_face == current_face)
				return face;
		}
		
		return current_face;			
	}
	
	inline uint32_t GetWorkHair()
	{
		Layer2Mod *chm = GetCurrentHairMod();
		
		if (chm)
		{
			return chm->work_hair;			
		}
		
		Layer2Mod *cm = GetCurrentMod();			
		if (cm)
		{
			uint32_t hair = cm->work_hair;
			if (hair != 0 && cm->slot_hair == current_hair)
				return hair;
		}
		
		return current_hair;			
	}
	
	void SetCurrentHairModIndex(int index)
	{
		auto it = hair_map.find(current_hair);
		if (it == hair_map.end())
			return;
		
		Layer2HairSlot *hs = it->second;
		
		if (index >= 0 && index < (int)hs->mods.size())
		{
			hs->mod_index = index;
		}
		else
		{
			hs->mod_index = -1;
		}
	}
	
	size_t GetNumHairModsForCurrentHair()
	{
		auto it = hair_map.find(current_hair);
		if (it == hair_map.end())
			return 0;
		
		return it->second->mods.size();
	}
	
	bool IsRandom() 
	{
		Layer2Mod *cm = GetCurrentMod();
		if (!cm)
			return false;
		
		return cm->is_random;
	}
	
	bool IsTransform() 
	{
		Layer2Mod *cm = GetCurrentMod();
		if (!cm)
			return false;
		
		return cm->is_transform;
	}
	
	bool operator==(const Layer2Slot &rhs) const
	{
		if (chara_owner != rhs.chara_owner)
			return false;
		
		if (costume != rhs.costume || player_index != rhs.player_index)
			return false;
		
		if (current_face != rhs.current_face || current_hair != rhs.current_hair || current_color != rhs.current_color || chara_hash != rhs.chara_hash)
			return false;
		
		if (mods != rhs.mods || mod_index != rhs.mod_index)
			return false;
		
		if (hair_map.size() != rhs.hair_map.size())
			return false;
		
		for (const auto &kv : hair_map)
		{
			auto it2 = rhs.hair_map.find(kv.first);
			if (it2 == rhs.hair_map.end() || !kv.second || !it2->second)
				return false;
			if (!(*kv.second == *it2->second))
				return false;
		}
		
		return true;
	}

    inline bool operator!=(const Layer2Slot &rhs) const
    {
        return !(*this == rhs);
    }
	
private:

	Layer2Slot(); // Disable normal constructor.
};

struct Layer2StageSlot
{
	
	uint32_t stage;
	std::vector<Layer2Mod *> mods;
	int mod_index; // -1 for vanilla	
	
	Layer2StageSlot(uint32_t stg) : stage(stg)
	{
		mod_index = -1;
	}
	
	Layer2Mod *GetCurrentMod()
	{
		if (mod_index < 0 || mod_index >= (int)mods.size())
			return nullptr;
		if (mods[mod_index] && mods[mod_index]->live_disabled)
			return nullptr;
		return mods[mod_index];
	}
	
	bool SetCurrentMod(Layer2Mod *mod)
	{
		if (mod == nullptr)
		{
			mod_index = -1;
			return true;
		}
		
		for (size_t i = 0; i < mods.size(); i++)
		{
			if (mods[i] == mod)
			{
				mod_index = (int)i;
				return true;
			}
		}
		
		return false;
	}
	
	inline bool Advance() // returns true if index changed
	{
		if (mods.size() == 0)
			return false;
		
		int n = (int)mods.size();
		for (int step = 0; step <= n; step++)
		{
			mod_index++;
			if (mod_index >= n)
			{
				mod_index = -1;
				return true;
			}
			if (mods[mod_index] && !mods[mod_index]->live_disabled)
				return true;
		}
		mod_index = -1;
		return false;
	}
	
	inline bool Rewind() // returns true if index changed
	{
		if (mods.size() == 0)
			return false;
		
		int n = (int)mods.size();
		for (int step = 0; step <= n; step++)
		{
			mod_index--;
			if (mod_index < -1)
			{
				mod_index = n - 1;
				if (mod_index >= 0 && mods[mod_index] && !mods[mod_index]->live_disabled)
					return true;
				continue;
			}
			if (mod_index == -1)
				return true;
			if (mods[mod_index] && !mods[mod_index]->live_disabled)
				return true;
		}
		mod_index = -1;
		return false;
	}
	
	inline bool Advance(bool direction_up)
	{
		if (direction_up)
			return Advance();
		
		return Rewind();
	}
	
	inline uint32_t GetWorkStage() 
	{
		if (mod_index >= 0 && mod_index < (int)mods.size() && mods[mod_index] && !mods[mod_index]->live_disabled)
		{
			return mods[mod_index]->work_stage;
		}
		
		return stage;			
	}
	
private:
	Layer2StageSlot(); // Disable normal constructor.
};

enum
{
	MODE_VS,
	MODE_ARCADE, // also time trial
	MODE_SURVIVAL,
	MODE_FREE_TRAINING
};

struct RandomQueue
{
	int mode;
	
	std::vector<Layer2Slot> rslots1;
	std::vector<Layer2Slot> rslots2;
	
	int next_p1;
	int next_p2;	
	
	RandomQueue()
	{
		mode = -1;
		next_p1 = next_p2 = 0;
	}
	
	void Reset()
	{
		mode = -1;
		next_p1 = next_p2 = 0;
		rslots1.clear();
		rslots2.clear();
	}
	
	inline int GetNext(uint32_t player_index) const
	{
		return (player_index == 0) ? next_p1 : next_p2;
	}
	
	inline std::vector<Layer2Slot> &GetQueue(uint32_t player_index)
	{
		return (player_index == 0) ? rslots1 : rslots2;
	}
	
	inline size_t QueueSize(uint32_t player_index) const
	{
		return (player_index == 0) ? rslots1.size() : rslots2.size();
	}
	
	inline Layer2Slot *GetNextSlot(uint32_t player_index)
	{
		int next = GetNext(player_index);
		std::vector<Layer2Slot> &queue = GetQueue(player_index);
		
		if (next < 0 || next >= (int)queue.size())
			return nullptr;
		
		return &queue[next];
	}
	
	inline Layer2Slot *GetSlotAt(uint32_t player_index, int index)
	{
		std::vector<Layer2Slot> &queue = GetQueue(player_index);
		
		if (index < 0 || index >= (int)queue.size())
			return nullptr;
		
		return &queue[index];
	}
	
	inline void Advance(uint32_t player_index)
	{
		if (player_index == 0)
			next_p1++;
		else
			next_p2++;
	}	
};

struct RandomStageQueue
{
	int mode;
	
	std::vector<Layer2StageSlot> rslots;
	int next;
	
	RandomStageQueue()
	{
		mode = -1;
		next = 0;
	}
	
	void Reset()
	{
		mode = -1;
		next = 0;
		rslots.clear();
	}
	
	inline int GetNext() const
	{
		return next;
	}
	
	inline std::vector<Layer2StageSlot> &GetQueue()
	{
		return rslots;
	}
	
	inline size_t QueueSize() const
	{
		return rslots.size();
	}
	
	inline Layer2StageSlot *GetNextSlot()
	{
		int next = GetNext();
		std::vector<Layer2StageSlot> &queue = GetQueue();
		
		if (next < 0 || next >= (int)queue.size())
			return nullptr;
		
		return &queue[next];
	}
	
	inline Layer2StageSlot *GetSlotAt(int index)
	{
		std::vector<Layer2StageSlot> &queue = GetQueue();
		
		if (index < 0 || index >= (int)queue.size())
			return nullptr;
		
		return &queue[index];
	}
	
	inline void Advance()
	{
		next++;
	}	
};

struct OverlayColorSwatch
{
	std::string name;
	uint32_t rgb;

	OverlayColorSwatch() : rgb(0x808080u) {}
	OverlayColorSwatch(const std::string &n, uint32_t c) : name(n), rgb(c) {}
};

struct OverlayCostumeEntry
{
	std::string mod_name;
	std::string friendly_name;
	std::string slot_name;
	uint32_t slot_hash;
	int mod_index;
	bool on_current_slot;
	bool active_on_slot;
	bool active_on_player;
	int active_color;
	std::vector<OverlayColorSwatch> colors;

	OverlayCostumeEntry() : slot_hash(0), mod_index(-1), on_current_slot(false), active_on_slot(false), active_on_player(false), active_color(0) {}
};

struct OverlayHairEntry
{
	std::string mod_name;
	std::string friendly_name;
	std::string slot_name;
	uint32_t slot_hash;
	int mod_index;
	bool on_current_hair;
	bool active_on_hair_slot;
	bool active_on_player;
	int active_color;
	std::vector<OverlayColorSwatch> colors;

	OverlayHairEntry() : slot_hash(0), mod_index(-1), on_current_hair(false), active_on_hair_slot(false), active_on_player(false), active_color(0) {}
};

struct OverlayFaceEntry
{
	std::string mod_name;
	std::string friendly_name;
	std::string slot_name;
	uint32_t slot_hash;
	int mod_index;
	bool on_current_face;
	bool active_on_player;
	int active_color;
	std::vector<OverlayColorSwatch> colors;

	OverlayFaceEntry() : slot_hash(0), mod_index(-1), on_current_face(false), active_on_player(false), active_color(0) {}
};

struct OverlayStageEntry
{
	std::string mod_name;
	std::string friendly_name;
	std::string stage_name;
	uint32_t stage_hash;
	int mod_index;
	bool on_current_stage;
	bool active_on_stage_slot;

	OverlayStageEntry() : stage_hash(0), mod_index(-1), on_current_stage(false), active_on_stage_slot(false) {}
};

struct OverlayCatalogMod
{
	int type; // MOD_TYPE_COSTUME / HAIR / STAGE / EXTRA
	std::string mod_name;
	std::string friendly_name;
	std::string chara_code;
	std::string slot_name;
	std::string extra_categories;
	uint32_t chara_owner;
	uint32_t slot_hash;
	bool active_p1;
	bool active_p2;
	bool active_stage;
	int catalog_index;

	OverlayCatalogMod() : type(0), chara_owner(0), slot_hash(0), active_p1(false), active_p2(false), active_stage(false), catalog_index(-1) {}
};

struct OverlayExtraEntryInfo
{
	std::string mod_name;
	std::string category;
	std::string label;
	bool enabled;
	int item_index;
	int active_color;
	std::vector<OverlayColorSwatch> colors;

	OverlayExtraEntryInfo() : enabled(false), item_index(-1), active_color(0) {}
};

struct OverlayPlayerSnapshot
{
	int player_index;
	std::string chara_code;
	uint32_t chara_owner;
	bool has_slot;
	std::string current_costume_slot;
	std::string active_costume_mod;
	std::string active_costume_mod_key;
	int active_costume_color;
	std::vector<OverlayColorSwatch> active_costume_colors;
	uint32_t current_costume_hash;
	std::string current_hair_slot;
	std::string active_hair_mod;
	std::string active_hair_mod_key;
	int active_hair_color;
	std::vector<OverlayColorSwatch> active_hair_colors;
	uint32_t current_hair_hash;
	std::string current_face_slot;
	std::string active_face_mod;
	std::string active_face_mod_key;
	int active_face_color;
	std::vector<OverlayColorSwatch> active_face_colors;
	uint32_t current_face_hash;
	int cat_cursor;
	std::vector<std::string> categories;
	std::vector<OverlayExtraEntryInfo> items;
	std::vector<OverlayCostumeEntry> costumes;
	std::vector<OverlayHairEntry> hairs;
	std::vector<OverlayFaceEntry> faces;

	OverlayPlayerSnapshot() : player_index(0), chara_owner(0), has_slot(false), active_costume_color(0), current_costume_hash(0), active_hair_color(0), current_hair_hash(0), active_face_color(0), current_face_hash(0), cat_cursor(0) {}
};

void layer2_init();
bool layer2_add_mod(const std::string &name, const std::string &ini_path, std::unordered_map<uint32_t, VirtualRdbEntry> *cfiles, std::unordered_map<uint32_t, VirtualRdbEntry> *mfiles,
					std::unordered_map<uint32_t, VirtualRdbEntry> *kfiles, std::unordered_map<uint32_t, VirtualRdbEntry> *ffiles, std::unordered_map<uint32_t, VirtualRdbEntry> *rfiles);
void layer2_finalization();

int layer2_get_active_player_index();
bool layer2_is_in_battle();
bool layer2_get_extra_overlay_snapshot(int player_index, OverlayPlayerSnapshot &out);
bool layer2_get_stage_overlay_snapshot(std::vector<OverlayStageEntry> &out, std::string &active_stage_name, std::string &active_stage_mod);
bool layer2_get_all_mods_catalog(std::vector<OverlayCatalogMod> &out);

void layer2_overlay_set_category(int player_index, const std::string &cat_name);
void layer2_overlay_toggle_item(int player_index, int item_index);
void layer2_overlay_cycle_category(int player_index, const std::string &cat_name, bool forward);
void layer2_overlay_clear_category(int player_index, const std::string &cat_name);
void layer2_overlay_clear_all(int player_index);
void layer2_overlay_select_costume(int player_index, uint32_t slot_hash, int mod_index);
void layer2_overlay_select_hair(int player_index, uint32_t hair_slot_hash, int mod_index);
void layer2_overlay_select_face(int player_index, uint32_t face_slot_hash, int mod_index);
void layer2_overlay_select_stage(uint32_t stage_hash, int mod_index);
bool layer2_overlay_activate_catalog_mod(int player_index, int catalog_index);
void layer2_overlay_set_mod_color(int player_index, const std::string &mod_name, int color_index);
void layer2_overlay_request_reload(int player_index);
void layer2_refresh_enabled_mods_ini();

bool layer2_get_slot_info_css();
void layer2_set_slot_info_css(bool enabled);
bool layer2_get_slot_info_sss();
void layer2_set_slot_info_sss(bool enabled);

#endif
