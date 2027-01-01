// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "FileIO.h"
#include "check.h"

using namespace exao;

int main() {
    // a Regressi-style file: Windows-1252, CRLF, counted sections
    std::string rw3 =
        "EVARISTE REGRESSI WINDOWS 1.0\r\n"
        "\xA3" "3 NOM VAR\r\nt\r\nU\r\nP\r\n"
        "\xA3" "3 GENRE VAR\r\n0\r\n0\r\n1\r\n"
        "\xA3" "3 UNITE VAR\r\ns\r\nV\r\nW\r\n"
        "\xA3" "3 PRECISION VAR\r\n4\r\n5\r\n4\r\n"
        "\xA3" "2 SIGNIF VAR\r\n\r\n\r\n"
        "\xA3" "1 TRIGO\r\n0\r\n"
        "\xA3" "2 MEMO GRANDEURS\r\n'puissance re\xE7ue\r\nP=U*U/100_W\r\n"
        "\xA3" "2 ACQUISITION\r\nCLAVIER\r\n\r\n"
        "\xA3" "0 GRAPHE VAR\r\n&1 X\r\nt\r\n&1 Y\r\nU\r\n&3 ZERO\r\n1\r\n1\r\n1\r\n"
        "\xA3" "1 PAGE COMMENT\r\npremi\xE8re s\xE9rie\r\n"
        "&3 VALEUR VAR\r\n0 1.5 \r\n0.5 2.5 \r\n1 3.5 \r\n"
        "&2 OPTIONS\r\n1\r\n1\r\n"
        "\xA3" "1 PAGE COMMENT\r\n\r\n"
        "&2 VALEUR VAR\r\n0 10 \r\n1 20 \r\n";
    Document d = parseSectioned(rw3);
    CHECK(d.quantities.size() == 3);
    CHECK(d.find("t") && d.find("t")->unit == "s");
    CHECK(d.find("U")->digits == 5);
    CHECK(d.find("P") && d.find("P")->kind == Kind::Calculated && d.find("P")->unit == "W");
    CHECK(d.memo.find("reçue") != std::string::npos);      // converted to UTF-8
    CHECK(d.pages.size() == 2);
    CHECK(d.pages[0].rows() == 3 && d.pages[1].rows() == 2);
    CHECK(d.pages[0].comment.find("première série") != std::string::npos);
    CHECK_NEAR(d.pages[0].columns["U"][1], 2.5, 0);
    CHECK_NEAR(d.pages[0].column("P")[2], 3.5 * 3.5 / 100, 1e-12);
    CHECK_NEAR(d.pages[1].column("P")[1], 4, 1e-12);
    CHECK(!d.modified);

    // rw3 round trip
    Document d2 = parseSectioned(writeRw3(d));
    CHECK(d2.pages.size() == 2 && d2.quantities.size() == 3);
    CHECK_NEAR(d2.pages[1].columns["U"][1], 20, 0);
    CHECK(d2.memo.find("reçue") != std::string::npos);
    CHECK(writeRw3(d).find("\r\n") != std::string::npos);

    // native round trip keeps everything, including what rw3 does not carry
    Quantity m; m.name = "m"; m.unit = "kg"; m.kind = Kind::Parameter; m.uncertainty = "0.001";
    d.addQuantity(m);
    d.pages[0].params["m"] = 0.25;
    d.pages[1].params["m"] = 0.5;
    d.find("U")->uncertainty = "0.02*U";
    d.find("t")->meaning = "temps";
    d.pages[1].name = "Essai B";
    d.modelText = "U(t) = a*t + b";
    d.degrees = true;
    d.comment = "TP du mardi\n";
    d.pages[0].columns["U"][1] = Value::nan();           // an empty cell
    std::string native = writeNative(d);
    CHECK(native.compare(0, 10, "LIBREXAO 1") == 0);
    Document d3 = parseSectioned(native);
    CHECK(d3.pages.size() == 2);
    CHECK(d3.pages[1].name == "Essai B");
    CHECK_NEAR(d3.pages[1].params["m"], 0.5, 0);
    CHECK(d3.find("m")->kind == Kind::Parameter && d3.find("m")->uncertainty == "0.001");
    CHECK(d3.find("U")->uncertainty == "0.02*U");
    CHECK(d3.find("t")->meaning == "temps");
    CHECK(d3.modelText == "U(t) = a*t + b");
    CHECK(d3.degrees);
    CHECK(d3.comment == "TP du mardi\n");
    CHECK(std::isnan(d3.pages[0].columns["U"][1]));
    CHECK_NEAR(d3.pages[0].columns["U"][2], 3.5, 0);
    CHECK(d3.pages[0].comment.find("première série") != std::string::npos);
    CHECK(writeNative(d3) == native);                      // stable

    CHECK_THROWS(parseSectioned("n'importe quoi\n1 2 3\n"));
    CHECK_THROWS(parseSectioned(""));

    // tables: tab-separated with names, units and meanings (documented layout)
    Table t1 = parseTable("t\ty\tz\ns\tm\tm\ntemps\taltitude\tdistance\n0\t0\t1\n0.1\t0.1\t2\n0.2\t0.3\t5\n");
    CHECK(t1.names.size() == 3 && t1.names[1] == "y");
    CHECK(t1.units[0] == "s" && t1.meanings[1] == "altitude");
    CHECK(t1.columns[2].size() == 3);
    CHECK_NEAR(t1.columns[2][2], 5, 0);
    // French CSV: semicolons, decimal commas, units in the header
    Table t2 = parseTable("Temps (s);Tension (V)\n0,0;1,25\n0,5;2,5\n1,0;\n");
    CHECK(t2.names[0] == "Temps" && t2.units[0] == "s" && t2.units[1] == "V");
    CHECK_NEAR(t2.columns[1][1], 2.5, 0);
    CHECK(std::isnan(t2.columns[1][2]));                   // empty cell kept
    // English CSV
    Table t3 = parseTable("time,temp\n0,20.5\n1,21.0\n");
    CHECK(t3.names[1] == "temp");
    CHECK_NEAR(t3.columns[1][0], 20.5, 0);
    // no header, spaces, comment lines before
    Table t4 = parseTable("mesures du 12 mars\n\n1 2\n3 4\n");
    CHECK(t4.names[0] == "c1" && t4.columns[1][1] == 4);
    CHECK(t4.comment.find("12 mars") != std::string::npos);
    // duplicate and unusable names are repaired
    Table t5 = parseTable("a;a;2b\n1;2;3\n");
    CHECK(t5.names[0] != t5.names[1]);
    CHECK(isValidName(t5.names[2]));
    CHECK_THROWS(parseTable("rien\nde\nnumérique\n"));

    Document doc;
    importTable(doc, t2, "essai");
    CHECK(doc.pages.size() == 1 && doc.pages[0].name == "essai");
    CHECK(doc.find("Tension")->unit == "V");
    importTable(doc, t2, "essai 2");
    CHECK(doc.pages.size() == 2);
    std::string out = writeTable(doc, doc.pages[0], ';', true);
    CHECK(out.find("Temps;Tension") == 0);
    CHECK(out.find("0,5;2,5") != std::string::npos);
    Table back = parseTable(out);
    CHECK(back.units[1] == "V");
    CHECK_NEAR(back.columns[1][1], 2.5, 0);

    // helpers
    std::string n, u;
    splitNameUnit("U [mV]", n, u); CHECK(n == "U" && u == "mV");
    splitNameUnit("d/cm", n, u); CHECK(n == "d" && u == "cm");
    splitNameUnit("x", n, u); CHECK(n == "x" && u.empty());
    CHECK(guessSeparator("1,5 2,5 3") == ' ');
    CHECK(guessSeparator("1,2,3") == ',');
    CHECK(cp1252ToUtf8("\xE9t\xE9") == "été");
    CHECK(utf8ToCp1252("été µ") == "\xE9t\xE9 \xB5");
    return report("fileio");
}
