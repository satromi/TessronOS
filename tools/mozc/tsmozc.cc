/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tsmozc.cc
 *	The conversion engine's C interface (include/ts/tsmozc.h)
 *
 *	The engine inside is MozcKserver (mozc/src/btron), which speaks the
 *	BTRON conversion-server protocol: it takes a BTRON key event and
 *	answers with the TIP record,
 *	its text in TRON code with the clauses as offsets in characters.
 *	Here the record is turned into UTF-8 with byte offsets, which is
 *	what the desktop draws and inserts.
 */

#include <cstring>
#include <istream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "base/config_file_stream.h"

#include "btron/kserver_protocol.h"
#include "btron/mozc_kserver.h"
#include "btron/tc_codec.h"
#include "config/config_handler.h"
#include "data_manager/data_manager.h"
#if __has_include("client/user_dictionary/user_dictionary_storage.h")
#include "client/user_dictionary/user_dictionary_storage.h"	/* mozc 3.35 and later */
#else
#include "dictionary/user_dictionary_storage.h"
#endif
#include "engine/engine.h"
#include "protocol/config.pb.h"
#include "protocol/user_dictionary_storage.pb.h"
#include "ts/tsmozc.h"

using mozc::btron::EVENT;
using mozc::btron::KTRLIST;
using mozc::btron::KTROUT;
using mozc::btron::MozcKserver;
using mozc::btron::TC;
using mozc::btron::UW;
using mozc::btron::W;

namespace {

std::unique_ptr<MozcKserver> engine;
mozc::Engine *converter = nullptr;	/* the engine inside, which reloads its dictionaries */
std::string note;

/* The TIP record, turned into the composition as the desktop takes it */
void to_out(const KTROUT &k, W status, tsmozc_out *out)
{
	const mozc::btron::TIPREC &rec = k.tip;
	std::string text;
	int n_cl = rec.n_cl;

	std::memset(out, 0, sizeof(*out));
	if ( n_cl > TSMOZC_CL_MAX ) {
		n_cl = TSMOZC_CL_MAX;
	}
	out->n_cl = n_cl;
	out->n_out = ( rec.n_out < n_cl ) ? rec.n_out : n_cl;
	out->clause = static_cast<int>(rec.clause & ~mozc::btron::TIP_YOMIMOD);
	out->yomi = ( rec.clause & mozc::btron::TIP_YOMIMOD ) != 0;
	out->caret = 0;

	/* each clause in turn, and where each begins in bytes */
	for ( int c = 0; c < n_cl && rec.cnv != nullptr && rec.cl_cnv != nullptr; c++ ) {
		const W from = rec.cl_cnv[c], to = rec.cl_cnv[c + 1];

		out->cl[c] = static_cast<int>(text.size());
		for ( W i = from; i < to; i++ ) {
			const TC t = rec.cnv[i];

			if ( t == 0xffa2 ) {
				i += 4;		/* a width annotation, not a letter */
				continue;
			}
			if ( static_cast<UW>(i) == rec.caret ) {
				out->caret = static_cast<int>(text.size());
			}
			std::string one = mozc::btron::TcToUtf8(&t, 1);
			if ( text.size() + one.size() + 1 > sizeof(out->text) ) {
				break;
			}
			text += one;
		}
		if ( static_cast<UW>(to) == rec.caret ) {
			out->caret = static_cast<int>(text.size());
		}
	}
	out->cl[n_cl] = static_cast<int>(text.size());
	std::memcpy(out->text, text.c_str(), text.size() + 1);

	if ( status > 0 ) {
		const UW s = static_cast<UW>(status);

		if ( s & mozc::btron::KTR_OUT )	out->flags |= TSMOZC_OUT;
		if ( s & mozc::btron::KTR_CNV )	out->flags |= TSMOZC_CNV;
		if ( s & mozc::btron::KTR_CAR )	out->flags |= TSMOZC_CAR;
		if ( s & mozc::btron::KTR_CL )	out->flags |= TSMOZC_CL;
		if ( ( s & mozc::btron::KTR_LSTCHG ) == mozc::btron::KTR_LSTCHG ) {
			out->flags |= TSMOZC_LIST | TSMOZC_LISTCHG;
		} else if ( s & mozc::btron::KTR_LSTREQ ) {
			out->flags |= TSMOZC_LIST;
		}
		out->sel = static_cast<int>(s & mozc::btron::KTR_SELMSK);
	}
}

/* A key event as the engine takes it */
int event(int kid, const EVENT &ev, tsmozc_out *out)
{
	KTROUT k;
	W r;

	if ( !engine ) {
		return -1;
	}
	std::memset(&k, 0, sizeof(k));
	r = engine->EventTrans(kid, ev, &k);
	if ( r == mozc::btron::kErrCkey ) {
		return TSMOZC_NOTMINE;
	}
	if ( r < 0 ) {
		return -1;
	}
	to_out(k, r, out);

	return static_cast<int>(out->flags);
}

using mozc::config::Config;

/* A line's value as a number: the digits after the name, 0 when there are none */
long number(const char *v, const char *end)
{
	long n = 0;
	bool minus = false;

	while ( v < end && ( *v == ' ' || *v == '\t' ) ) v++;
	if ( v < end && *v == '-' ) {
		minus = true;
		v++;
	}
	while ( v < end && *v >= '0' && *v <= '9' ) {
		n = n * 10 + ( *v++ - '0' );
	}
	return minus ? -n : n;
}

/* The switches a line may turn on and off: the name and the field */
struct Switch {
	const char *name;
	void (Config::*set)(bool);
};

const Switch switches[] = {
	{ "use_date_conversion",		&Config::set_use_date_conversion },
	{ "use_single_kanji_conversion",	&Config::set_use_single_kanji_conversion },
	{ "use_symbol_conversion",		&Config::set_use_symbol_conversion },
	{ "use_number_conversion",		&Config::set_use_number_conversion },
	{ "use_emoticon_conversion",		&Config::set_use_emoticon_conversion },
	{ "use_calculator",			&Config::set_use_calculator },
	{ "use_t13n_conversion",		&Config::set_use_t13n_conversion },
	{ "use_zip_code_conversion",		&Config::set_use_zip_code_conversion },
	{ "use_spelling_correction",		&Config::set_use_spelling_correction },
	{ "use_auto_conversion",		&Config::set_use_auto_conversion },
	{ "auto_switch_composition_mode",	&Config::set_auto_switch_composition_mode },
	{ "incognito_mode",			&Config::set_incognito_mode },
};

/*
 * mozc's romaji table with "nn" giving ん and leaving the second n to
 * start the next kana: "kanna" is かんな, and a lone n at the end is ん
 * as it always is. Empty when the table could not be read.
 */
std::string one_n_table()
{
	std::unique_ptr<std::istream> in =
		mozc::ConfigFileStream::OpenReadText("system://romanji-hiragana.tsv");
	std::string t;
	const std::string from = "\nnn\t\xe3\x82\x93\n", to = "\nnn\t\xe3\x82\x93\tn\n";

	if ( in == nullptr ) {
		return std::string();
	}
	t.assign(std::istreambuf_iterator<char>(*in), std::istreambuf_iterator<char>());
	const size_t at = t.find(from);
	if ( at == std::string::npos ) {
		return std::string();
	}
	t.replace(at, from.size(), to);
	return t;
}

}  // namespace

extern "C" int tsmozc_start(const void *dict, unsigned long size)
{
	if ( engine ) {
		return 0;
	}
	if ( dict == nullptr || size == 0 ) {
		return -1;
	}
	MozcKserver::UseBtronProfile();
	auto data = mozc::DataManager::CreateFromArray(
		absl::string_view(static_cast<const char *>(dict), size),
		MOZC_DATASET_MAGIC_NUMBER_LENGTH);
	if ( !data.ok() ) {
		return -1;
	}
	auto made = mozc::Engine::CreateEngine(*std::move(data));
	if ( !made.ok() ) {
		return -1;
	}
	converter = made->get();
	engine = std::make_unique<MozcKserver>(*std::move(made));
	note = MozcKserver::profile_note;

	return 0;
}

extern "C" const char *tsmozc_note(void)
{
	std::string more = MozcKserver::TakeNote();

	if ( !more.empty() ) {
		note += "\n" + more;
	}
	return note.c_str();
}

extern "C" int tsmozc_open(int mode)
{
	W m = ( mode & TSMOZC_M_ROMAN ) ? mozc::btron::TIP_ROMAN1 : mozc::btron::TIP_KANA;

	if ( !engine ) {
		return -1;
	}
	/* composing straight away; the text is only letters */
	m |= mozc::btron::TIP_CNVMD | mozc::btron::TIP_TCONLY;
	return static_cast<int>(engine->OpenSession(m));
}

extern "C" int tsmozc_input(int kid, int mode)
{
	if ( !engine ) {
		return -1;
	}
	return static_cast<int>(engine->Control(kid, ( mode & TSMOZC_M_ROMAN )
		? mozc::btron::KCM_ROMAMODE : mozc::btron::KCM_KANAMODE));
}

extern "C" void tsmozc_close(int kid)
{
	if ( engine ) {
		(void)engine->CloseSession(kid);
	}
}

extern "C" int tsmozc_key(int kid, unsigned int code, unsigned int stat,
			  tsmozc_out *out)
{
	EVENT ev;

	std::memset(&ev, 0, sizeof(ev));
	ev.type = mozc::btron::EV_KEYDWN;
	ev.data.key.code = static_cast<TC>(code);
	ev.stat = stat;

	return event(kid, ev, out);
}

extern "C" int tsmozc_choose(int kid, int n, tsmozc_out *out)
{
	EVENT ev;

	std::memset(&ev, 0, sizeof(ev));
	ev.type = static_cast<W>(mozc::btron::TIP_EVENT | mozc::btron::EV_KEYDWN);
	ev.data.key.code = mozc::btron::KC_CNV;
	ev.data.key.keytop = static_cast<mozc::btron::UH>(n);

	return event(kid, ev, out);
}

extern "C" int tsmozc_list(int kid, char *buf, int size, int *p_count,
			   int *p_first, int *p_total)
{
	std::vector<uint8_t> room(mozc::btron::kBaseSizeOfKTRLIST + 8192 * sizeof(TC));
	KTRLIST *lst = reinterpret_cast<KTRLIST *>(room.data());
	W chosen;
	int at = 0, count = 0;

	if ( !engine || buf == nullptr || size <= 0 ) {
		return -1;
	}
	chosen = engine->ListTrans(kid, lst, 8192);
	if ( chosen < 0 ) {
		return -1;
	}
	/* each candidate, as UTF-8 ending in 0 */
	for ( W i = 0, n = 0; n < lst->cont && i < lst->len; n++ ) {
		W e = i;

		while ( e < lst->len && lst->sel[e] != 0 ) {
			e++;
		}
		std::string one = mozc::btron::TcToUtf8(&lst->sel[i], static_cast<size_t>(e - i));
		if ( at + static_cast<int>(one.size()) + 1 > size ) {
			break;
		}
		std::memcpy(buf + at, one.c_str(), one.size() + 1);
		at += static_cast<int>(one.size()) + 1;
		count++;
		i = e + 1;
	}
	if ( p_count != nullptr ) *p_count = count;
	if ( p_first != nullptr ) *p_first = lst->first;
	if ( p_total != nullptr ) *p_total = lst->total;

	return static_cast<int>(chosen);
}

extern "C" void tsmozc_flush(void)
{
	if ( engine ) {
		(void)engine->EndTrans(0);
	}
}

/*
 * The user dictionary written as the engine keeps it -- one dictionary
 * in its storage file in the profile directory -- and the engine told to
 * read it again. The file is the engine's copy: what the person
 * registered is kept by the system, which gives it here whole.
 */
extern "C" int tsmozc_words(const char *tsv, unsigned long size)
{
	using Entry = mozc::user_dictionary::UserDictionary::Entry;
	using Pos = mozc::user_dictionary::UserDictionary;

	if ( !engine || converter == nullptr ) {
		return -1;
	}
	mozc::UserDictionaryStorage storage(
		mozc::UserDictionaryStorage::GetDefaultUserDictionaryFileName());
	mozc::user_dictionary::UserDictionaryStorage &proto = storage.GetProto();
	mozc::user_dictionary::UserDictionary *dic = proto.add_dictionaries();

	dic->set_id(1);
	dic->set_name("ユーザ辞書");
	for ( unsigned long at = 0; at < size; ) {
		unsigned long end = at, t1, t2;

		while ( end < size && tsv[end] != '\n' ) end++;
		for ( t1 = at; t1 < end && tsv[t1] != '\t'; t1++ ) ;
		for ( t2 = t1 + 1; t2 < end && tsv[t2] != '\t'; t2++ ) ;
		if ( t1 > at && t2 < end && t2 > t1 + 1 ) {
			int pos = 0;

			for ( unsigned long i = t2 + 1; i < end && tsv[i] >= '0' && tsv[i] <= '9'; i++ ) {
				pos = pos * 10 + ( tsv[i] - '0' );
			}
			if ( !Pos::PosType_IsValid(pos) || pos == 0 ) {
				pos = Pos::NOUN;
			}
			Entry *e = dic->add_entries();
			e->set_key(std::string(tsv + at, t1 - at));
			e->set_value(std::string(tsv + t1 + 1, t2 - t1 - 1));
			e->set_pos(static_cast<Pos::PosType>(pos));
		}
		at = end + 1;
	}
	if ( !storage.Lock() ) {
		return -1;
	}
	const bool saved = storage.Save().ok();
	storage.UnLock();
	if ( !saved ) {
		return -1;
	}
	return converter->ReloadAndWait() ? 0 : -1;
}

/*
 * The person's settings: mozc's default configuration with what this
 * system has always turned off -- the suggestions and the realtime
 * conversion, whose windows have no place among the candidates shown
 * (MozcKserver::ApplyCandidateWindow) -- and then what each line sets.
 */
extern "C" int tsmozc_config(const char *text, unsigned long size)
{
	if ( !engine ) {
		return -1;
	}
	Config c(*mozc::config::ConfigHandler::GetSharedDefaultConfig());
	int list_after = 2;
	int roman = 0;

	c.set_use_history_suggest(false);
	c.set_use_dictionary_suggest(false);
	c.set_use_realtime_conversion(false);
	for ( unsigned long at = 0; text != nullptr && at < size; ) {
		unsigned long end = at, n;

		while ( end < size && text[end] != '\n' ) end++;
		for ( n = at; n < end && text[n] != '\t' && text[n] != ' '; n++ ) ;
		const std::string name(text + at, n - at);
		const long v = number(text + n, text + end);
		bool known = false;

		for ( const Switch &sw : switches ) {
			if ( name == sw.name ) {
				(c.*sw.set)(v != 0);
				known = true;
			}
		}
		if ( name == "punctuation_method" && Config::PunctuationMethod_IsValid(static_cast<int>(v)) ) {
			c.set_punctuation_method(static_cast<Config::PunctuationMethod>(v));
		} else if ( name == "symbol_method" && Config::SymbolMethod_IsValid(static_cast<int>(v)) ) {
			c.set_symbol_method(static_cast<Config::SymbolMethod>(v));
		} else if ( name == "history_learning_level" && Config::HistoryLearningLevel_IsValid(static_cast<int>(v)) ) {
			c.set_history_learning_level(static_cast<Config::HistoryLearningLevel>(v));
		} else if ( name == "shift_key_mode_switch" && Config::ShiftKeyModeSwitch_IsValid(static_cast<int>(v)) ) {
			c.set_shift_key_mode_switch(static_cast<Config::ShiftKeyModeSwitch>(v));
		} else if ( name == "session_keymap" ) {
			/* the maps made for a keyboard: the others are for phones and tests */
			if ( v == Config::ATOK || v == Config::MSIME || v == Config::KOTOERI ) {
				c.set_session_keymap(static_cast<Config::SessionKeymap>(v));
			}
		} else if ( name == "auto_conversion_key" ) {
			c.set_auto_conversion_key(static_cast<uint32_t>(v));
		} else if ( name == "list_after" ) {
			list_after = ( v < 0 ) ? 0 : static_cast<int>(v);
		} else if ( name == "roman_table" ) {
			roman = static_cast<int>(v);
		} else if ( !known && !name.empty() && name[0] != '#' ) {
			MozcKserver::Note("config: \"%s\" not known", name.c_str());
		}
		at = end + 1;
	}
	if ( roman == 1 ) {
		const std::string t = one_n_table();

		if ( t.empty() ) {
			MozcKserver::Note("config: the romaji table could not be read");
		} else {
			c.set_custom_roman_table(t);
		}
	}
	engine->SetHostConfig(c, list_after);
	return 0;
}

extern "C" int tsmozc_clear(void)
{
	if ( !engine ) {
		return -1;
	}
	return engine->ClearLearning() ? 0 : -1;
}
