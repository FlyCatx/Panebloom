#include "support/test_harness.h"

#include "common/json.h"
#include "common/schema.h"
#include "cJSON.h"
using namespace dw;
using namespace test;



TEST_CASE(SchemaValidatesTypesAndRanges) {
  const std::string schema_text =
      "{\"type\":\"object\",\"additionalProperties\":false,"
      "\"required\":[\"name\",\"count\"],"
      "\"properties\":{\"name\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":8,"
      "\"pattern\":\"^[a-z]+$\"},\"count\":{\"type\":\"integer\",\"minimum\":1,"
      "\"maximum\":10}}}";
  dw::schema::Validator validator;
  std::string error;
  CHECK(validator.LoadText(schema_text, &error));
  dw::json::Document document;
  CHECK(dw::json::Document::Parse("{\"name\":\"abc\",\"count\":3}", dw::json::Limits{},
                                  &document, &error));
  CHECK(validator.Validate(document.root(), &error));
  dw::json::Document bad;
  CHECK(dw::json::Document::Parse("{\"name\":\"ABC\",\"count\":3}", dw::json::Limits{},
                                  &bad, &error));
  std::vector<std::string> errors;
  CHECK(!validator.Validate(bad.root(), &errors));
  CHECK(!errors.empty());
  CHECK(errors[0].find("pattern") != std::string::npos);
}

TEST_CASE(SchemaRejectsUnknownKeywords) {
  dw::schema::Validator validator;
  std::string error;
  CHECK(!validator.LoadText("{\"type\":\"object\",\"$ref\":\"#/x\"}", &error));
  CHECK(error.find("unsupported") != std::string::npos);
  CHECK(!validator.LoadText("{\"type\":\"object\",\"oneOf\":[]}", &error));
}

TEST_CASE(SchemaSupportsBooleanSchemasAndEnum) {
  dw::schema::Validator validator;
  std::string error;
  CHECK(validator.LoadText(
      "{\"type\":\"array\",\"items\":{\"enum\":[\"a\",\"b\"]},\"uniqueItems\":true,"
      "\"minItems\":1,\"maxItems\":2}",
      &error));
  dw::json::Document document;
  CHECK(dw::json::Document::Parse("[\"a\",\"b\"]", dw::json::Limits{}, &document, &error));
  CHECK(validator.Validate(document.root(), &error));
  dw::json::Document duplicate;
  CHECK(dw::json::Document::Parse("[\"a\",\"a\"]", dw::json::Limits{}, &duplicate, &error));
  CHECK(!validator.Validate(duplicate.root(), &error));
}

TEST_CASE(SchemaRejectsInvalidSchemaDefinitions) {
  dw::schema::Validator validator;
  std::string error;
  CHECK(!validator.LoadText("{\"type\":\"bogus\"}", &error));
  CHECK(!validator.LoadText("{\"type\":\"string\",\"minLength\":-1}", &error));
  CHECK(!validator.LoadText("{\"type\":\"string\",\"pattern\":\"[\"}", &error));
}
