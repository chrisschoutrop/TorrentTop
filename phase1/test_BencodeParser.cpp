#include "BencodeParser.hpp"

#include <algorithm>

#ifndef FUZZER
#define BOOST_TEST_MODULE test_BencodeParser
#include <boost/test/unit_test.hpp>

class test_Parser
{
	public:
		static std::vector<std::byte> convert_string_to_bytes(const std::string& inputs_string)
		{
			std::vector<std::byte> bytes;
			bytes.resize(inputs_string.size());

			for(uint64_t i_char = 0; i_char < inputs_string.size(); ++i_char)
			{
				bytes[i_char] = static_cast<std::byte>(inputs_string[i_char]);
			}

			return bytes;
		}
		static std::vector<std::vector<std::byte>> convert_strings_to_bytes(const std::vector<std::string>& inputs_strings)
		{
			std::vector<std::vector<std::byte>> inputs(inputs_strings.size());
			for(uint64_t i_str = 0; i_str<inputs_strings.size(); ++i_str)
			{
				const std::string& str = inputs_strings[i_str];
				inputs[i_str] = convert_string_to_bytes(str);
			}
			return inputs;
		}

		static bool span_equals_string(std::span<const std::byte> span, const std::string& expected)
		{
			return std::ranges::equal(span, expected, [](const std::byte a, const char b)
			{
				return (a == static_cast<std::byte>(b));
			});
		}

		static void test_integers()
		{
			std::vector<std::string> inputs_strings
			{
				"i0e",
				"i42e",
				"i-42e"
			};
			std::vector<std::vector<std::byte>> inputs = convert_strings_to_bytes(inputs_strings);

			std::vector<int64_t> expected
			{
				0,
				42,
				-42
			};

			for(uint64_t i = 0; i < expected.size(); ++i)
			{
				Parser P(inputs[i]);
				BencodeValue result = P.parse_integer();
				BOOST_REQUIRE(result.get_int() == expected[i]);

				int64_t expected_pos = inputs_strings[i].size();
				BOOST_REQUIRE(P.m_pos == expected_pos);
			}
		}
		static void test_bytes()
		{
			std::vector<std::string> inputs_strings
			{
				"0:",
				"7:bencode",
				"1:\x27",
				"10:horseHorse",
				"13:hello world!!"
			};
			std::vector<std::string> expected_strings
			{
				"",
				"bencode",
				"\x27",
				"horseHorse",
				"hello world!!"
			};
			std::vector<std::vector<std::byte>> inputs = convert_strings_to_bytes(inputs_strings);
			std::vector<std::vector<std::byte>> expected = convert_strings_to_bytes(expected_strings);

			for(uint64_t i = 0; i < expected.size(); ++i)
			{
				Parser P(inputs[i]);
				BencodeValue result = P.parse_bytes();
				BOOST_REQUIRE(result.get_bytes().size() == expected[i].size());
				BOOST_REQUIRE(result.get_bytes() == expected[i]);

				int64_t expected_pos = inputs_strings[i].size();
				BOOST_REQUIRE(P.m_pos == expected_pos);
			}
		}

		static void test_list()
		{
			/*
			Test inputs:
			li1ei2ee        ["bencode",-20]
			le              []
			li1ei2ee        [1, 2]
			lli1ei2eei3ee   [[1, 2], 3] (nested)
			*/
			{
				std::string input_string = "l7:bencodei-20ee";
				std::vector<std::byte> input = convert_string_to_bytes(input_string);

				Parser P(input);
				BencodeValue result = P.parse_list();

				BOOST_REQUIRE(result.get_list().size() == 2);

				BOOST_REQUIRE(result.get_list()[0].get_bytes() == convert_string_to_bytes("bencode"));
				BOOST_REQUIRE(result.get_list()[1].get_int() == -20);
			}
			{
				std::string input_string = "le";
				std::vector<std::byte> input = convert_string_to_bytes(input_string);

				Parser P(input);
				BencodeValue result = P.parse_list();

				BOOST_REQUIRE(result.get_list().size() == 0);
			}
			{
				std::string input_string = "li1ei2ee";
				std::vector<std::byte> input = convert_string_to_bytes(input_string);

				Parser P(input);
				BencodeValue result = P.parse_list();

				BOOST_REQUIRE(result.get_list().size() == 2);

				BOOST_REQUIRE(*result.get_list()[0].as_int() == 1);
				BOOST_REQUIRE(*result.get_list()[1].as_int() == 2);
			}
			{
				std::string input_string = "lli1ei2eei3ee";
				std::vector<std::byte> input = convert_string_to_bytes(input_string);

				Parser P(input);
				BencodeValue result = P.parse_list();

				BOOST_REQUIRE(result.get_list().size() == 2);
				const List sublist = result.get_list()[0].get_list();
				BOOST_REQUIRE(sublist.size() == 2);
				BOOST_REQUIRE(sublist[0].get_int() == 1);
				BOOST_REQUIRE(sublist[1].get_int() == 2);
				BOOST_REQUIRE(result.get_list()[1].get_int() == 3);
			}
		}

		static void test_dict()
		{
			/*
			Ideas for inputs:
			    de  {}
			    d3:bar4:spam4:lang2:ene     {"bar": "spam", "lang": "en"}
			    d3:fooi-1e4:spamli1ei2eee   {"foo": -1, "spam": [1, 2]}
			*/
			{
				std::string input_string = "de";
				std::vector<std::byte> input = convert_string_to_bytes(input_string);

				Parser P(input);
				BencodeValue result = P.parse_dict();
				BOOST_REQUIRE(result.get_dict().size() == 0);
			}
			{
				std::string input_string = "d3:bar4:spam4:lang2:ene";
				std::vector<std::byte> input = convert_string_to_bytes(input_string);

				Parser P(input);
				BencodeValue result = P.parse_dict();

				BOOST_REQUIRE(result.get_dict().size() == 2);
				Bytes expected_key;
				Bytes expected_val;
				expected_key = convert_string_to_bytes("bar");
				expected_val = convert_string_to_bytes("spam");
				BOOST_REQUIRE(result.get_dict().contains(expected_key));
				BOOST_REQUIRE(result.get_dict().at(expected_key).get_bytes() == expected_val);
				expected_key = convert_string_to_bytes("lang");
				expected_val = convert_string_to_bytes("en");
				BOOST_REQUIRE(result.get_dict().contains(expected_key));
				BOOST_REQUIRE(result.get_dict().at(expected_key).get_bytes() == expected_val);
			}
			{
				std::string input_string = "d3:fooi-1e4:spamli1ei2eee";
				std::vector<std::byte> input = convert_string_to_bytes(input_string);

				Parser P(input);
				BencodeValue result = P.parse_dict();
				BOOST_REQUIRE(result.get_dict().size() == 2);
				Bytes expected_key1, expected_key2;
				expected_key1 = convert_string_to_bytes("foo");
				expected_key2 = convert_string_to_bytes("spam");
				BOOST_REQUIRE(result.get_dict().contains(expected_key1));
				BOOST_REQUIRE(result.get_dict().contains(expected_key2));
				BOOST_REQUIRE(result.get_dict().at(expected_key1).get_int() == -1);
				BOOST_REQUIRE(result.get_dict().at(expected_key2).as_list() != nullptr);
				BOOST_REQUIRE(result.get_dict().at(expected_key2).get_list()[0].get_int() == 1);
				BOOST_REQUIRE(result.get_dict().at(expected_key2).get_list()[1].get_int() == 2);
			}
		}

		static void test_parse()
		{
			/*
			Ideas for inputs:
			    d1:ad3:barli1ei2ee3:bazd2:xxi0eeee      {"a": {"bar": [1, 2], "baz": {"xx": 277}}}
			*/
			{
				std::string input_string = "d1:ad3:barli1ei2ee3:bazd2:xxi277eeee";
				std::vector<std::byte> input = convert_string_to_bytes(input_string);

				Parser P(input);
				BencodeValue result = P.parse();

				// Re-parsing the same Parser instance must reset m_pos and
				// reproduce the same result (parse() is re-entrant).
				BencodeValue reparsed = P.parse();
				BOOST_REQUIRE(reparsed.get_dict().size() == 1);
				BOOST_REQUIRE(span_equals_string(reparsed.raw, input_string));
				BOOST_REQUIRE(result.get_dict().size() == 1);
				BOOST_REQUIRE(result.get_dict().contains(convert_string_to_bytes("a")));
				BOOST_REQUIRE(result.get_dict().at(convert_string_to_bytes("a")).get_dict().contains(convert_string_to_bytes("bar")));
				BOOST_REQUIRE(result.get_dict().at(convert_string_to_bytes("a")).get_dict().contains(convert_string_to_bytes("baz")));
				BOOST_REQUIRE(result.get_dict().at(convert_string_to_bytes("a")).get_dict().at(convert_string_to_bytes("bar")).as_list() != nullptr);
				BOOST_REQUIRE(result.get_dict().at(convert_string_to_bytes("a")).get_dict().at(convert_string_to_bytes("bar")).get_list()[0].get_int() == 1);
				BOOST_REQUIRE(result.get_dict().at(convert_string_to_bytes("a")).get_dict().at(convert_string_to_bytes("bar")).get_list()[1].get_int() == 2);
				BOOST_REQUIRE(result.get_dict().at(convert_string_to_bytes("a")).get_dict().at(convert_string_to_bytes("baz")).as_dict() != nullptr);
				BOOST_REQUIRE(result.get_dict().at(convert_string_to_bytes("a")).get_dict().at(convert_string_to_bytes("baz")).get_dict().contains(convert_string_to_bytes("xx")));
				BOOST_REQUIRE(result.get_dict().at(convert_string_to_bytes("a")).get_dict().at(convert_string_to_bytes("baz")).get_dict().at(convert_string_to_bytes("xx")).get_int() == 277);

				BOOST_REQUIRE(span_equals_string(result.raw, input_string));

				// Value of key "a" -> inner dict
				const BencodeValue& val_a = result.get_dict().at(convert_string_to_bytes("a"));
				BOOST_REQUIRE(span_equals_string(val_a.raw, "d3:barli1ei2ee3:bazd2:xxi277eee"));

				// Value of key "bar" -> list [1, 2]
				const BencodeValue& val_bar = val_a.get_dict().at(convert_string_to_bytes("bar"));
				BOOST_REQUIRE(span_equals_string(val_bar.raw, "li1ei2ee"));

				// Elements of the list
				BOOST_REQUIRE(span_equals_string(val_bar.get_list()[0].raw, "i1e"));
				BOOST_REQUIRE(span_equals_string(val_bar.get_list()[1].raw, "i2e"));

				// Value of key "baz" -> nested dict {"xx": 277}
				const BencodeValue& val_baz = val_a.get_dict().at(convert_string_to_bytes("baz"));
				BOOST_REQUIRE(span_equals_string(val_baz.raw, "d2:xxi277ee"));

				// Value of key "xx" -> integer 277
				const BencodeValue& val_xx = val_baz.get_dict().at(convert_string_to_bytes("xx"));
				BOOST_REQUIRE(span_equals_string(val_xx.raw, "i277e"));
			}
		}

		static void test_integer_invalid()
		{
			/*
			    i42         missing terminator e
			    ie          no digits
			    i+42e       plus sign not allowed
			    i1.5e       not an integer
			    i--1e       double minus
			    i12-34e     minus in the middle
			    i42x        wrong terminator
			    i4 2e       whitespace inside
			    i42Ee       uppercase E
			    il42e       non-digit after i
			    i007e       leading zero in integer
			    i-0e        negative zero
			    i-3-4e      non-consecutive double -
			    i1.123e     only integers, not float
			    i0x27e      only base10
			    i0b10e      only base10
			    i1267650600228229401496703205376e   2^100, does not fit in i64
			*/
			std::vector<std::string> inputs_strings
			{
				"i42",
				"ie",
				"i+5e",
				"i+42e",
				"i1.5e",
				"i--1e",
				"i12-34e",
				"i42x",
				"i4 2e",
				"i42Ee",
				"il42e",
				"i007e",
				"i-0e",
				"i-e",
				"i-3-4e",
				"i1.123e",
				"i0x27e",
				"i0b10e",
				"i1267650600228229401496703205376e",
			};
			std::vector<std::vector<std::byte>> inputs = convert_strings_to_bytes(inputs_strings);

			for(uint64_t i = 0; i < inputs.size(); ++i)
			{
				bool exceptionThrown = false;
				bool unexpectedSuccess = false;
				try
				{
					//https://stackoverflow.com/questions/15668309/c-assertion-function-to-check-that-exception-is-thrown
					Parser P(inputs[i]);
					BencodeValue result = P.parse_integer();
					unexpectedSuccess = true;
				} catch(...)
				{
					exceptionThrown = true;
				}
				if (unexpectedSuccess) BOOST_FAIL(std::string("#e29e5d: ") + inputs_strings[i]);
				BOOST_REQUIRE(exceptionThrown);
			}
		}
		static void test_bytes_invalid()
		{
			/*
			    4:spa       data shorter than declared length
			    a:spam      non-numeric length
			    -1:abc      negative length
			    :spam       empty length
			    4:          length declared, no data
			    1.5:abc     decimal length
			    999:abc     length exceeds available data
			*/
			std::vector<std::string> inputs_strings
			{
				"4:spa",
				"a:spam",
				"-1:abc",
				":spam",
				"4:",
				"1.5:abc",
				"999:abc",
			};
			std::vector<std::vector<std::byte>> inputs = convert_strings_to_bytes(inputs_strings);

			for(uint64_t i = 0; i < inputs.size(); ++i)
			{
				bool exceptionThrown = false;
				bool unexpectedSuccess = false;
				try
				{
					//https://stackoverflow.com/questions/15668309/c-assertion-function-to-check-that-exception-is-thrown
					Parser P(inputs[i]);
					BencodeValue result = P.parse_bytes();
					unexpectedSuccess = true;
				} catch(...)
				{
					exceptionThrown = true;
				}
				if (unexpectedSuccess) BOOST_FAIL(std::string("#46188c: ") + inputs_strings[i]);
				BOOST_REQUIRE(exceptionThrown);
			}
		}
		static void test_parse_invalid()
		{
			/*
			    (empty string)              no value at all
			    l                           list with no terminator
			    d                           dict with no terminator
			    li1e                        list missing closing e
			    l4:spam                     list missing closing e
			    l4:spami1e                  outer list unterminated
			    e                           stray terminator used as a value
			    d3:bar                      key with no value, unterminated
			    d3:bar3:spam                dict missing closing e

			    i42ee                       extra e after complete integer
			    i42e42                      junk after complete integer
			    4:spame                     junk after complete byte string
			    lee                         extra e after complete list
			    1:ab                        length says 1, extra b left over
			    d3:bar3:spamee              extra e after complete dict
			    d4:spam3:bar4:lang2:ene     keys not sorted (spam before bar)

			    d1:ai0e1:ai1e               duplicate key a
			    di1e1:ae                    non-byte-string key (integer)
			    dl4:spame1:ae               non-byte-string key (list)

			     i42e                       leading whitespace
			    x42e                        unknown type marker

			    00:abc                      leading zero in byte length
			*/
			std::vector<std::string> inputs_strings
			{
				"",
				"l",
				"d",
				"li1e",
				"l4:spam",
				"l4:spami1e",
				"e",
				"d3:bar",
				"d3:bar3:spam",
				"i42ee",
				"i42e42",
				"4:spame",
				"lee",
				"1:ab",
				"d3:bar3:spamee",
				"d4:spam3:bar4:lang2:ene",
				"d1:ai0e1:ai1e",
				"di1e1:ae",
				"dl4:spame1:ae",
				" i42e",
				"x42e",
				"i007e",
				"i-0e",
				"00:abc",
			};
			std::vector<std::vector<std::byte>> inputs = convert_strings_to_bytes(inputs_strings);

			for(uint64_t i = 0; i < inputs.size(); ++i)
			{
				bool exceptionThrown = false;
				bool unexpectedSuccess = false;
				try
				{
					//https://stackoverflow.com/questions/15668309/c-assertion-function-to-check-that-exception-is-thrown
					Parser P(inputs[i]);
					BencodeValue result = P.parse();
					unexpectedSuccess = true;
				} catch(...)
				{
					exceptionThrown = true;
				}
				if (unexpectedSuccess) BOOST_FAIL(std::string("#0a9e8b: ") + inputs_strings[i]);
				BOOST_REQUIRE(exceptionThrown);
			}
		}

		static void test_element_limit()
		{
			/*
			Memory-amplification guard (H1/M1): a list of tiny values must not be able to force
			unbounded heap growth. The element budget counts every parsed value, including the top-level
			list itself, so a top-level list may hold at most m_max_elements - 1 children:
			    - a list with m_max_elements children -> total count reaches max+1 -> rejected
			    - a list with m_max_elements - 1 children -> total count is exactly max -> accepted
			test_Parser is a friend of Parser, so the private limit constant is accessible here.
			*/
			const int64_t max_elements = Parser::m_max_elements;

			// 1) At the cap boundary (max elements as children): must throw (std::invalid_argument from parse_value()).
			bool exceptionThrown = false;
			bool unexpectedSuccess = false;

			try
			{
				std::string input = "l";
				input.reserve(3 * max_elements + 1);

				for (int64_t i = 0; i < max_elements; ++i)
				{
					input += "0:"; // one empty-string element per iteration
				}

				input += "e";

				std::vector<std::byte> bytes = convert_string_to_bytes(input);
				Parser P(bytes);
				BencodeValue result = P.parse();
				unexpectedSuccess = true;
			}
			catch (const std::exception& e)
			{
				exceptionThrown = true;
			}

			if (unexpectedSuccess) BOOST_FAIL("#5d8f2a: list above the element limit was not rejected");
			BOOST_REQUIRE(exceptionThrown);

			// 2) One below the cap boundary (max-1 children, total count exactly max): must still parse.
			std::string input_ok = "l";
			input_ok.reserve(3 * (max_elements - 1) + 1);

			for (int64_t i = 0; i < max_elements - 1; ++i)
			{
				input_ok += "0:";
			}

			input_ok += "e";

			std::vector<std::byte> bytes_ok = convert_string_to_bytes(input_ok);
			Parser P_ok(bytes_ok);
			BencodeValue result_ok = P_ok.parse();
			BOOST_REQUIRE(result_ok.is_list());
			BOOST_REQUIRE(result_ok.get_list().size() == static_cast<size_t>(max_elements - 1));
		}

		static void test_random_inputs()
		{
			/*
			Idea:
			If we have an encoder too we can encode random data
			and see if we break anything.

			For now just check that it doesn't segfault or similar
			*/
			static volatile size_t sink = 0;
			const int64_t N_test = 100;
			std::mt19937 rng(42);
			std::poisson_distribution<int64_t> dist_length(1000);
			std::uniform_int_distribution<u_int8_t> dist_bytes(0x0, 0xff);

			for(int64_t i = 0; i < N_test; ++i)
			{
				std::vector<std::byte> input(dist_length(rng));

				for (size_t j = 0; j < input.size(); j++)
				{
					input[j] = static_cast<std::byte>(dist_bytes(rng));
				}

				try
				{
					Parser P(input);
					BencodeValue result = P.parse();
					sink = sink + sizeof(result);
				}
				catch(...)
				{
					;
				}
			}
		}


};

BOOST_AUTO_TEST_CASE(test_integers)
{
	test_Parser::test_integers();
}

BOOST_AUTO_TEST_CASE(test_bytes)
{
	test_Parser::test_bytes();
}

BOOST_AUTO_TEST_CASE(test_list)
{
	test_Parser::test_list();
}

BOOST_AUTO_TEST_CASE(test_dict)
{
	test_Parser::test_dict();
}

BOOST_AUTO_TEST_CASE(test_parse)
{
	test_Parser::test_parse();
}

BOOST_AUTO_TEST_CASE(test_integer_invalid)
{
	test_Parser::test_integer_invalid();
}

BOOST_AUTO_TEST_CASE(test_bytes_invalid)
{
	test_Parser::test_bytes_invalid();
}

BOOST_AUTO_TEST_CASE(test_parse_invalid)
{
	test_Parser::test_parse_invalid();
}

BOOST_AUTO_TEST_CASE(test_element_limit)
{
	test_Parser::test_element_limit();
}

BOOST_AUTO_TEST_CASE(test_random_inputs)
{
	test_Parser::test_random_inputs();
}
#endif  // !FUZZER

#ifdef FUZZER
// fuzz_target.cc
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *Data, size_t Size)
{
	std::span<const std::byte> input(
	    reinterpret_cast<const std::byte*>(Data),
	    Size
	);

	try
	{
		Parser P(input);
		BencodeValue result = P.parse();
	}
	catch(...)
	{

	}

	return 0;
}
#endif
