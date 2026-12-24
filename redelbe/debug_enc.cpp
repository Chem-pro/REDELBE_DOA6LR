#include "redelbe.h"
#include "debug.h"

typedef size_t (* CBC_Decryption_ProcessData_Type)(void *, uint8_t *, const uint8_t *, size_t);
static CBC_Decryption_ProcessData_Type CBC_Decryption_ProcessData;

typedef void (* MakeKeyLR_Type)(void *, const uint8_t *, void *, void *);
static MakeKeyLR_Type MakeKeyLR_Orig;

typedef void *(* AesCbcDecryptLR_Type)(void *, uint8_t *, uint32_t, void *, uint8_t, void *);
static AesCbcDecryptLR_Type AesCbcDecryptLR_Orig;

static bool auto_uncompress;
static SRWLOCK g_enc_lock = SRWLOCK_INIT;
static LONG g_dec_counter = 0;

static void dump_decrypted_buf(const uint8_t *data, size_t length, const char *tag)
{
	if (!data || length == 0)
		return;
	LONG idx = InterlockedIncrement(&g_dec_counter) - 1;
	std::string file_name = std::string("REDELBE/DECRYPTED/") + tag + "_" + Utils::ToString((int)idx) + ".bin";
	if (auto_uncompress && length >= 2 && data[0] == 0x78 && (data[1] == 0x9C || data[1] == 0x01 || data[1] == 0xDA))
	{
		uint32_t uncomp_size = (uint32_t)(length * 8);
		if (uncomp_size < 0x10000) uncomp_size = 0x10000;
		uint8_t *uncomp = new uint8_t[uncomp_size];
		if (Utils::UncompressZlib(uncomp, &uncomp_size, data, (uint32_t)length))
		{
			Utils::WriteFileBool(file_name, uncomp, uncomp_size, true, true);
			delete[] uncomp;
			return;
		}
		DPRINTF("Warning: failed to uncompress %s_%ld. Dumping raw.\n", tag, idx);
		delete[] uncomp;
	}
	Utils::WriteFileBool(file_name, data, length, true, true);
}

extern "C"
{

PUBLIC void SetupDumpKeysLR(MakeKeyLR_Type orig)
{
	MakeKeyLR_Orig = orig;
}

PUBLIC void DumpKeys_LR_Patched(void *pthis, const uint8_t *key, void *r8, void *outSched)
{
	if (key)
	{
		char hex[65] = {};
		for (int i = 0; i < 32; i++)
			snprintf(hex + i * 2, 3, "%02X", key[i]);
		AcquireSRWLockExclusive(&g_enc_lock);
		DPRINTF("AES-256 Key (from 0x%x): %s\n", (uint32_t)RelAddress(BRA(0)), hex);
		ReleaseSRWLockExclusive(&g_enc_lock);
	}
	if (MakeKeyLR_Orig)
		MakeKeyLR_Orig(pthis, key, r8, outSched);
}

PUBLIC void SetupDumpDecryptedLR(AesCbcDecryptLR_Type orig)
{
	AesCbcDecryptLR_Orig = orig;
	ini.GetBooleanValue("Debug", "auto_uncompress_decrypted", &auto_uncompress, false);
}

PUBLIC void *AES_CBC_Decrypt_LR_Patched(void *pthis, uint8_t *buf, uint32_t len, void *a4, uint8_t ivIdx, void *a6)
{
	void *ret = AesCbcDecryptLR_Orig ? AesCbcDecryptLR_Orig(pthis, buf, len, a4, ivIdx, a6) : nullptr;
	dump_decrypted_buf(buf, len, "cbc");
	return ret;
}

PUBLIC void SetupDumpDecrypted(CBC_Decryption_ProcessData_Type orig)
{
	CBC_Decryption_ProcessData = orig;
	
	ini.GetBooleanValue("Debug", "auto_uncompress_decrypted", &auto_uncompress, false);
}

PUBLIC size_t CBC_Decryption_ProcessData_Patched(void *pthis, uint8_t *outString, const uint8_t *inString, size_t length)
{
	static int file_counter = 0;
	
	size_t ret = CBC_Decryption_ProcessData(pthis, outString, inString, length);
	
	/*DPRINTF("Called from %p\n", BRA(0));
	DPRINTF("%s\n", Utils::BinaryString(inString, 0x10, false).c_str());
	DPRINTF("%s\n", Utils::BinaryString(inString+0x10, 0x10, false).c_str());*/
	
	std::string file_name = "REDELBE/DECRYPTED/" + Utils::ToString(file_counter) + ".bin";
	
	if (auto_uncompress && outString[0] == 0x78 && outString[1] == 0x9C)
	{
		uint32_t uncomp_size = length*4;
		uint8_t *uncomp = new uint8_t[uncomp_size];
		
		if (Utils::UncompressZlib(uncomp, &uncomp_size, outString, length))
		{
			Utils::WriteFileBool(file_name, uncomp, uncomp_size, true, true);
			delete[] uncomp;
			
			file_counter++;
			return ret;
		}
		else
		{
			DPRINTF("Warning: failed to uncompress %d. It will be dumped compressed instead.\n", file_counter);
			delete[] uncomp;
		}
	}	
	
	// Dump uncompressed
	Utils::WriteFileBool(file_name, outString, length, true, true);
	file_counter++;
	
	return ret;
}

} // extern "C"
