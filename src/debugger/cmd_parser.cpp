/*
	cmd_parser.cpp — Tokenizer and command dispatch implementation
*/

#include "debugger/cmd_parser.h"
#include "debugger/dbg_io.h"
#include "util/macroman.h"

#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstring>

bool ParseNumber(std::string_view text, uint64_t &outVal)
{
	int base = 10;
	if (text.starts_with('$'))
	{
		base = 16;
		text.remove_prefix(1);
	}
	else if (text.starts_with("0x") || text.starts_with("0X"))
	{
		base = 16;
		text.remove_prefix(2);
	}

	uint64_t val = 0;
	const char *end = text.data() + text.size();
	const auto [stop, error] = std::from_chars(text.data(), end, val, base);
	if (error != std::errc{} || stop != end) return false;
	outVal = val;
	return true;
}

/* A number that doesn't fit in 64 bits is a Word, which no command takes for a number */
static Token NumberToken(std::string text)
{
	Token t{Token::Kind::Number, std::move(text), 0};
	if (!ParseNumber(t.text, t.numValue)) t.kind = Token::Kind::Word;
	return t;
}

std::vector<Token> Tokenize(std::string_view line)
{
	std::vector<Token> tokens;
	int pos = 0;
	int len = static_cast<int>(line.size());

	/* Track adjacency so callers can rejoin tokens the lexer split,
	   e.g. the duration "5s" (Number 5, Word s). */
	size_t lastCount = 0;
	int lastEnd = -1;
	bool startGlued = false;

	while (pos < len)
	{
		/* Close the token the previous iteration produced, if any */
		if (tokens.size() != lastCount)
		{
			tokens.back().glued = startGlued;
			lastCount = tokens.size();
			lastEnd = pos;
		}

		/* Skip whitespace */
		while (pos < len && (line[pos] == ' ' || line[pos] == '\t' || line[pos] == '\r'))
			++pos;
		if (pos >= len) break;

		startGlued = (pos == lastEnd);
		char c = line[pos];

		/* Quoted string — everything between quotes is one Word token */
		if (c == '"')
		{
			++pos; /* skip opening quote */
			int start = pos;
			while (pos < len && line[pos] != '"')
				++pos;
			Token t;
			t.kind = Token::Kind::Word;
			t.text = std::string(line.substr(start, pos - start));
			t.numValue = 0;
			t.quoted = true;
			tokens.push_back(std::move(t));
			if (pos < len) ++pos; /* skip closing quote */
			continue;
		}

		/* Multi-char operators */
		if (pos + 1 < len)
		{
			char c2 = line[pos + 1];
			if ((c == '=' && c2 == '=') || (c == '!' && c2 == '=') || (c == '<' && c2 == '=') ||
				(c == '>' && c2 == '=') || (c == '&' && c2 == '&') || (c == '-' && c2 == '-'))
			{
				Token t;
				t.kind = Token::Kind::Operator;
				t.text = std::string(line.substr(pos, 2));
				t.numValue = 0;
				tokens.push_back(std::move(t));
				pos += 2;
				continue;
			}
		}

		/* Single-char operators */
		if (c == '<' || c == '>' || c == '&' || c == '+' || c == '-' || c == '=' || c == '*' ||
			c == '(' || c == ')' || c == '/' || c == '#')
		{
			Token t;
			t.kind = Token::Kind::Operator;
			t.text = std::string(1, c);
			t.numValue = 0;
			tokens.push_back(std::move(t));
			++pos;
			continue;
		}

		/* $hex literal */
		if (c == '$')
		{
			int start = pos;
			++pos;
			while (pos < len && std::isxdigit(static_cast<unsigned char>(line[pos])))
				++pos;
			tokens.push_back(NumberToken(std::string(line.substr(start, pos - start))));
			continue;
		}

		/* 0x hex or plain decimal */
		if (std::isdigit(static_cast<unsigned char>(c)))
		{
			int start = pos;
			if (c == '0' && pos + 1 < len && (line[pos + 1] == 'x' || line[pos + 1] == 'X'))
			{
				pos += 2;
				while (pos < len && std::isxdigit(static_cast<unsigned char>(line[pos])))
					++pos;
			}
			else
			{
				while (pos < len && std::isdigit(static_cast<unsigned char>(line[pos])))
					++pos;
			}
			tokens.push_back(NumberToken(std::string(line.substr(start, pos - start))));
			continue;
		}

		/* Word */
		if (std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '.')
		{
			int start = pos;
			while (pos < len && (std::isalnum(static_cast<unsigned char>(line[pos])) ||
								 line[pos] == '_' || line[pos] == '.'))
				++pos;
			Token t;
			t.kind = Token::Kind::Word;
			t.text = std::string(line.substr(start, pos - start));
			t.numValue = 0;
			tokens.push_back(std::move(t));
			continue;
		}

		/* Anything else: let the command decide.  Dropping it would hide typos. */
		Token t;
		t.kind = Token::Kind::Operator;
		t.text = std::string(1, c);
		t.numValue = 0;
		tokens.push_back(std::move(t));
		++pos;
	}
	if (tokens.size() != lastCount) tokens.back().glued = startGlued;

	/* Sentinel */
	Token end;
	end.kind = Token::Kind::End;
	end.numValue = 0;
	tokens.push_back(std::move(end));
	return tokens;
}

std::string JoinTokens(const std::vector<Token> &args, size_t from, size_t to)
{
	std::string out;
	for (size_t i = from; i < to && i < args.size() && !args[i].isEnd(); ++i)
	{
		if (i > from && !args[i].glued) out += ' ';
		out += args[i].text;
	}
	return out;
}

std::string TakeGlued(const std::vector<Token> &args, size_t &i)
{
	const size_t from = i;
	int depth = 0;
	while (i < args.size() && !args[i].isEnd() && (i == from || args[i].glued || depth > 0))
	{
		if (args[i].isOperator("(")) ++depth;
		if (args[i].isOperator(")")) --depth;
		++i;
	}
	return JoinTokens(args, from, i);
}

const CmdEntry *DispatchCommand(std::string_view input, const CmdEntry *table, int tableSize,
								DbgIO *io)
{
	if (input.empty()) return nullptr;

	std::vector<const CmdEntry *> matches;

	for (int i = 0; i < tableSize; ++i)
	{
		const auto &e = table[i];
		/* Exact match on name or shortcut */
		if (e.name == input || (!e.shortcut.empty() && e.shortcut == input))
		{
			return &e;
		}
		/* Prefix match on name */
		if (e.name.size() > input.size() && e.name.substr(0, input.size()) == input)
		{
			matches.push_back(&e);
		}
	}

	if (matches.size() == 1)
	{
		return matches[0];
	}
	if (matches.size() > 1)
	{
		if (io)
		{
			io->write("Ambiguous command '%.*s'. Candidates:", static_cast<int>(input.size()),
					  input.data());
			for (auto *m : matches)
				io->write(" %.*s", static_cast<int>(m->name.size()), m->name.data());
			io->write("\n");
		}
		else
		{
			std::printf("Ambiguous command '%.*s'. Candidates:", static_cast<int>(input.size()),
						input.data());
			for (auto *m : matches)
				std::printf(" %.*s", static_cast<int>(m->name.size()), m->name.data());
			std::printf("\n");
		}
		return nullptr;
	}

	if (io)
		io->write("Unknown command '%.*s'. Type 'help' for a list.\n",
				  static_cast<int>(input.size()), input.data());
	else
		std::printf("Unknown command '%.*s'. Type 'help' for a list.\n",
					static_cast<int>(input.size()), input.data());
	return nullptr;
}

/* ── Format spec parser for x command ──────────────── */

FmtSpec ParseFmtSpec(const std::string &spec)
{
	static constexpr int kMaxCount = 10'000'000; /* more than a Mac has, and far from wrapping */
	FmtSpec f;
	int pos = 0;
	int len = static_cast<int>(spec.size());

	/* Leading digits = count */
	if (pos < len && spec[pos] >= '0' && spec[pos] <= '9')
	{
		f.count = 0;
		while (pos < len && spec[pos] >= '0' && spec[pos] <= '9')
		{
			if (f.count > kMaxCount)
			{
				f.valid = false;
				return f;
			}
			f.count = f.count * 10 + (spec[pos] - '0');
			++pos;
		}
	}

	/* Size letter */
	if (pos < len && (spec[pos] == 'b' || spec[pos] == 'w' || spec[pos] == 'l'))
	{
		f.size = spec[pos++];
	}

	/* Format letter */
	if (pos < len && (spec[pos] == 'x' || spec[pos] == 'd' || spec[pos] == 's' ||
					  spec[pos] == 'p' || spec[pos] == 'i' || spec[pos] == 't'))
	{
		f.format = spec[pos++];
	}

	f.valid = (pos == len);

	return f;
}

/* ── Pattern parser for the find command ───────────── */

std::vector<int> ParseFindPattern(const std::vector<Token> &args, size_t i, std::string &outErr)
{
	std::vector<int> pattern;
	while (i < args.size() && !args[i].isEnd())
	{
		if (args[i].quoted)
		{
			for (char c : MacRomanFromUTF8(args[i].text))
				pattern.push_back(static_cast<uint8_t>(c));
			++i;
			continue;
		}

		const std::string text = TakeGlued(args, i);
		std::string_view hex = text;
		if (hex.starts_with('$'))
			hex.remove_prefix(1);
		else if (hex.starts_with("0x") || hex.starts_with("0X"))
			hex.remove_prefix(2);

		const std::string digits = (hex.size() == 1 ? "0" : "") + std::string(hex);
		if (digits.empty() || digits.size() % 2 != 0)
		{
			outErr = "'" + text + "' is not a whole number of bytes";
			return {};
		}
		for (size_t j = 0; j < digits.size(); j += 2)
		{
			const std::string pair = digits.substr(j, 2);
			uint32_t val = 0;
			if (pair == "??")
				pattern.push_back(-1);
			else if (ParseNumber("$" + pair, val))
				pattern.push_back(static_cast<int>(val));
			else
			{
				outErr = "'" + text + "' is not hex bytes, ?? or a \"string\"";
				return {};
			}
		}
	}
	if (pattern.empty()) outErr = "no pattern to look for";
	return pattern;
}
