#include "support/test_harness.h"

#include "common/json.h"
#include "common/strings.h"
#include "cJSON.h"
using namespace dw;
using namespace test;


using dw::json::Limits;


TEST_CASE(JsonAcceptsValidDocument) {
  const std::string text =
      "{\"name\":\"value\",\"number\":-12.5e2,\"flag\":true,\"nothing\":null,"
      "\"array\":[1,2,3],\"unicode\":\"\\u4e2d\\u6587\",\"escaped\":\"a\\n\\t\\\"b\"}";
  Limits limits;
  dw::json::Error error;
  CHECK(dw::json::Validate(text, limits, &error));
  dw::json::Document document;
  std::string parse_error;
  CHECK(dw::json::Document::Parse(text, limits, &document, &parse_error));
  CHECK_EQ(dw::json::PrintUnformatted(document.root()).empty(), false);
  const cJSON* name = cJSON_GetObjectItemCaseSensitive(document.root(), "name");
  CHECK(cJSON_IsString(name));
  CHECK_EQ(std::string(name->valuestring), std::string("value"));
}

TEST_CASE(JsonRejectsDuplicateKeys) {
  Limits limits;
  dw::json::Error error;
  CHECK(!dw::json::Validate("{\"a\":1,\"a\":2}", limits, &error));
  CHECK(error.message.find("duplicate") != std::string::npos);
}

TEST_CASE(JsonRejectsInvalidUtf8AndNul) {
  Limits limits;
  dw::json::Error error;
  CHECK(!dw::json::Validate("{\"a\":\"\xC0\xAF\"}", limits, &error));
  std::string with_nul = "{\"a\":\"x";
  with_nul.push_back('\0');
  with_nul += "y\"}";
  CHECK(!dw::json::Validate(with_nul, limits, &error));
  CHECK(!dw::json::Validate("{\"a\":\"\\uD800\"}", limits, &error));
  CHECK(!dw::json::Validate("{\"a\":\"\\uDC00\"}", limits, &error));
}

TEST_CASE(JsonRejectsMalformedNumbersAndSyntax) {
  Limits limits;
  dw::json::Error error;
  CHECK(!dw::json::Validate("{\"a\":NaN}", limits, &error));
  CHECK(!dw::json::Validate("{\"a\":Infinity}", limits, &error));
  CHECK(!dw::json::Validate("{\"a\":01}", limits, &error));
  CHECK(!dw::json::Validate("{\"a\":1.}", limits, &error));
  CHECK(!dw::json::Validate("{\"a\":1e}", limits, &error));
  CHECK(!dw::json::Validate("[1,2,]", limits, &error));
  CHECK(!dw::json::Validate("{\"a\":1} trailing", limits, &error));
  CHECK(!dw::json::Validate("{\"a\":1e9999}", limits, &error));
}

TEST_CASE(JsonRejectsExcessiveDepth) {
  Limits limits;
  limits.max_depth = 4;
  std::string deep = "[";
  for (int i = 0; i < 10; ++i) deep += "[";
  for (int i = 0; i < 10; ++i) deep += "]";
  deep += "]";
  dw::json::Error error;
  CHECK(!dw::json::Validate(deep, limits, &error));
}

TEST_CASE(JsonRejectsOversizeAndInvalidEscape) {
  Limits limits;
  limits.max_bytes = 8;
  dw::json::Error error;
  CHECK(!dw::json::Validate("{\"a\":\"1234567890\"}", limits, &error));
  CHECK(!dw::json::Validate("{\"a\":\"\\q\"}", limits, &error));
}

TEST_CASE(JsonParseFailureLeavesNoDocument) {
  dw::json::Document document;
  std::string error;
  CHECK(!dw::json::Document::Parse("{\"a\":1,\"a\":2}", Limits{}, &document, &error));
  CHECK(document.root() == nullptr);
}

TEST_CASE(Utf8ValidationAndEscape) {
  CHECK(dw::IsValidUtf8("plain", 5));
  CHECK(dw::IsValidUtf8("\xE4\xB8\xAD\xE6\x96\x87", 6));
  CHECK(!dw::IsValidUtf8("\xC0\xAF", 2));
  CHECK(!dw::IsValidUtf8("\xED\xA0\x80", 3));
  CHECK_EQ(dw::JsonEscape("a\"b\\c\n"), std::string("a\\\"b\\\\c\\n"));
}
