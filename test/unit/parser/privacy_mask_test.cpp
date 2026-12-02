// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <parser/privacy_mask.hpp>
#include <parser/template_mask.hpp>

#include <string>
#include <string_view>

using nesso::parser::MaskEmails;
using nesso::parser::MaskTemplate;
using nesso::parser::PrivacyMask;

TEST_CASE("an address is one placeholder", "[privacy_mask]")
{
    CHECK(MaskEmails("alice@example.org") == "<*>");
    CHECK(MaskEmails("mail to alice.smith+tag@mail.example.org failed") == "mail to <*> failed");
    CHECK(MaskEmails("login postgres@db ok") == "login <*> ok");
    CHECK(MaskEmails("<alice@example.org>") == "<<*>>");
    CHECK(MaskEmails("from=bob_x%y-z@a-b.c,") == "from=<*>,");
    CHECK(MaskEmails("a@b c@d") == "<*> <*>");
}

TEST_CASE("placeholders count as parts of an address", "[privacy_mask]")
{
    CHECK(MaskEmails("<*>@example.org") == "<*>");
    CHECK(MaskEmails("alice@<*>") == "<*>");
    CHECK(MaskEmails("alice@<*>.org") == "<*>");
    CHECK(MaskEmails("<*>@<*>") == "<*>");
}

TEST_CASE("addresses that share bytes are one placeholder", "[privacy_mask]")
{
    CHECK(MaskEmails("a@b@c") == "<*>");
    CHECK(MaskEmails("a@b.@c") == "<*>");
    CHECK(MaskEmails("a@b_c@d") == "<*>");
    CHECK(MaskEmails("q@_a@b") == "<*>");
    CHECK(MaskEmails("q@+a@b x") == "<*> x");
    CHECK(MaskEmails("p@q@_a@b") == "<*>");
}

TEST_CASE("near-misses stay", "[privacy_mask]")
{
    CHECK(MaskEmails("").empty());
    CHECK(MaskEmails("no address here") == "no address here");
    CHECK(MaskEmails("@here") == "@here");
    CHECK(MaskEmails("a@") == "a@");
    CHECK(MaskEmails("a@.org") == "a@.org");
    CHECK(MaskEmails("...@example.org") == "...@example.org");
    CHECK(MaskEmails("a @ b") == "a @ b");
    CHECK(MaskEmails("@@") == "@@");
    CHECK(MaskEmails("<*>@") == "<*>@");
}

TEST_CASE("leading and trailing dots stay outside the address", "[privacy_mask]")
{
    CHECK(MaskEmails("..alice@example.org.") == "..<*>.");
    CHECK(MaskEmails("q@.a@b") == "q@.<*>");
    CHECK(MaskEmails("alice@example.org..") == "<*>..");
}

TEST_CASE("masking twice changes nothing more", "[privacy_mask]")
{
    for (const std::string_view text :
         {"a@b@c", "q@.a@b", "q@_a@b", "q@%a@b", "..alice@example.org.", "x <*>@<*> y", "a@b.@c d@e"})
    {
        const std::string once = MaskEmails(text);
        CHECK(MaskEmails(once) == once);
    }
}

TEST_CASE("privacy text is the template with addresses masked", "[privacy_mask]")
{
    CHECK(PrivacyMask("connect 10.0.0.1:5432 from dn228 as alice@example.org id "
                      "123e4567-e89b-12d3-a456-426614174000") == "connect <*> from <*> as <*> id <*>");
    CHECK(PrivacyMask("2026-12-02 10:00:00 db-primary user=alice ok") == "<*> db-primary user=alice ok");
    for (const std::string_view text : {"", "plain words", "block blk_10 done at 12:34", "path /var/log/app2.log"})
    {
        CHECK(PrivacyMask(text) == MaskTemplate(text));
    }
}
