"""Compare logical VCS changes against DuckDB's own typed equality oracle."""
from harness import Engine, RepositoryCase, sql
import unittest

# Expressions are independently inserted into real typed SQL tables. Equal
# variants deliberately differ in spelling/representation in several cases.
# (case, SQL type, before, equivalent candidate, changed value, nested JSON)
CASES = [
    ("boolean", "BOOLEAN", "TRUE", "1::BOOLEAN", "FALSE", False),
    ("tinyint", "TINYINT", "-128", "-128", "127", False),
    ("smallint", "SMALLINT", "-32768", "-32768", "32767", False),
    ("integer", "INTEGER", "-2147483648", "-2147483648", "2147483647", False),
    ("bigint", "BIGINT", "-9223372036854775808", "-9223372036854775808", "9223372036854775807", False),
    ("hugeint", "HUGEINT", "'-170141183460469231731687303715884105728'", "'-170141183460469231731687303715884105728'", "'170141183460469231731687303715884105727'", False),
    ("utinyint", "UTINYINT", "0", "0", "255", False),
    ("usmallint", "USMALLINT", "0", "0", "65535", False),
    ("uinteger", "UINTEGER", "0", "0", "4294967295", False),
    ("ubigint", "UBIGINT", "18446744073709551614", "'18446744073709551614'", "'18446744073709551615'", False),
    ("uhugeint", "UHUGEINT", "'340282366920938463463374607431768211454'", "'340282366920938463463374607431768211454'", "'340282366920938463463374607431768211455'", False),
    ("bignum", "BIGNUM", "'12345678901234567890123456789012345678901234567890'", "'12345678901234567890123456789012345678901234567890'", "'12345678901234567890123456789012345678901234567891'", False),
    ("decimal4", "DECIMAL(4,2)", "1.2", "1.20", "1.21", False),
    ("decimal9", "DECIMAL(9,4)", "-99999.9999", "-99999.9999", "-99999.9998", False),
    ("decimal18", "DECIMAL(18,4)", "99999999999999.9998", "99999999999999.9998", "99999999999999.9999", False),
    ("decimal38", "DECIMAL(38,18)", "'99999999999999999999.123456789012345678'", "'99999999999999999999.123456789012345678'", "'99999999999999999999.123456789012345679'", False),
    ("float", "FLOAT", "1.25", "1.250", "1.250001", False),
    ("double", "DOUBLE", "1.0", "1.00", "1.0000000000000002", False),
    ("signed_zero", "DOUBLE", "'-0.0'", "'0.0'", "1", False),
    ("nan", "DOUBLE", "'NaN'", "'nan'", "'Infinity'", False),
    ("infinity", "DOUBLE", "'Infinity'", "'inf'", "'-Infinity'", False),
    ("unicode", "VARCHAR", "'café'", "'café'", "'café'", False),
    ("varchar_empty", "VARCHAR", "''", "''", "' '", False),
    ("varchar_nul", "VARCHAR", "chr(0) || 'a'", "chr(0) || 'a'", "chr(0) || 'b'", False),
    ("blob", "BLOB", "from_hex('00FF80')", "from_hex('00ff80')", "from_hex('00FF81')", False),
    ("bit", "BIT", "'00101'", "'00101'", "'101'", False),
    ("uuid", "UUID", "'00112233-4455-6677-8899-aabbccddeeff'", "'00112233-4455-6677-8899-AABBCCDDEEFF'", "'00112233-4455-6677-8899-aabbccddeefe'", False),
    ("date", "DATE", "'2000-02-29'", "'2000-02-29'", "'2000-03-01'", False),
    ("date_infinity", "DATE", "'infinity'", "'infinity'", "'-infinity'", False),
    ("time", "TIME", "'23:59:59.999998'", "'23:59:59.999998'", "'23:59:59.999999'", False),
    ("time_ns", "TIME_NS", "'12:00:00.000000001'", "'12:00:00.000000001'", "'12:00:00.000000002'", False),
    ("time_tz", "TIME WITH TIME ZONE", "'12:00:00+02'", "'10:00:00+00'", "'10:01:00+00'", False),
    ("timestamp_s", "TIMESTAMP_S", "'2024-01-01 00:00:00'", "'2024-01-01 00:00:00.0'", "'2024-01-01 00:00:01'", False),
    ("timestamp_ms", "TIMESTAMP_MS", "'2024-01-01 00:00:00.001'", "'2024-01-01 00:00:00.0010'", "'2024-01-01 00:00:00.002'", False),
    ("timestamp", "TIMESTAMP", "'2024-01-01 00:00:00.000001'", "'2024-01-01 00:00:00.0000010'", "'2024-01-01 00:00:00.000002'", False),
    ("timestamp_ns", "TIMESTAMP_NS", "'2024-01-01 00:00:00.000000001'", "'2024-01-01 00:00:00.000000001'", "'2024-01-01 00:00:00.000000002'", False),
    ("timestamp_tz", "TIMESTAMPTZ", "'2024-01-01 12:00:00+02'", "'2024-01-01 10:00:00+00'", "'2024-01-01 10:00:00.000001+00'", False),
    ("interval", "INTERVAL", "'1 month'", "'30 days'", "'31 days'", False),
    ("enum", "ENUM ('red','blue')", "'red'", "'red'", "'blue'", False),
    ("list", "INTEGER[]", "[1,NULL,2]", "[1,NULL,2]", "[1,2,NULL]", True),
    ("array", "INTEGER[3]", "[1,NULL,2]", "[1,NULL,2]", "[2,NULL,1]", True),
    ("struct", "STRUCT(a BIGINT,b VARCHAR)", "{'a':1,'b':NULL}", "{'b':NULL,'a':1}", "{'a':2,'b':NULL}", True),
    ("map", "MAP(VARCHAR, INTEGER)", "MAP(['a','b'],[1,NULL])", "MAP(['a','b'],[1,NULL])", "MAP(['a','b'],[2,NULL])", True),
    ("nested", "STRUCT(a INTEGER[], b STRUCT(c VARCHAR))", "{'a':[1,NULL],'b':{'c':'z'}}", "{'a':[1,NULL],'b':{'c':'z'}}", "{'a':[1,NULL],'b':{'c':'y'}}", True),
    ("union", "UNION(i INTEGER,s VARCHAR)", "union_value(i:=1)", "union_value(i:=1)", "union_value(s:='1')", True),
    ("variant", "VARIANT", "1::VARIANT", "1::VARIANT", "2::VARIANT", True),
    ("timestamp_infinity", "TIMESTAMP", "'infinity'", "'infinity'", "'-infinity'", False),
    ("json", "JSON", """'{"a":1,"b":null}'""", """'{"a":1,"b":null}'""", """'{"a":2,"b":null}'""", True),
]


def populate(q, table, typ, old, equivalent, changed, after):
    q(f"CREATE TABLE {table}(id INTEGER PRIMARY KEY, v {typ})")
    values = (equivalent, changed, "NULL", old, "NULL") if after else (old, old, old, "NULL", "NULL")
    q(f"INSERT INTO {table} VALUES " + ",".join(f"({i},{v})" for i, v in enumerate(values, 1)))


def expected(q, old_table, new_table):
    return q(f"""SELECT 'update', CAST(a.id AS VARCHAR)
        FROM {old_table} a JOIN {new_table} b USING(id)
        WHERE a.v IS DISTINCT FROM b.v ORDER BY a.id""")


class TypedOracleSmoke(unittest.TestCase):
    def test_oracle_matrix_executes_real_sql(self):
        engine = Engine()
        self.addCleanup(engine.close)
        for name, typ, old, equivalent, changed, _ in CASES:
            with self.subTest(type=name):
                for table, after in [("before_values", False), ("after_values", True)]:
                    engine.execute(f"DROP TABLE IF EXISTS {table}")
                    populate(engine.execute, table, typ, old, equivalent, changed, after)
                actual = expected(engine.execute, "before_values", "after_values")
                self.assertEqual([row[1] for row in actual if row[1] != "1"], ["2", "3", "4"])


class TypedDiff(RepositoryCase):
    def check_type(self, name, typ, old, equivalent, changed, nested):
        populate(self.q, "repo.main.values_t", typ, old, equivalent, changed, False)
        base = self.commit("before " + name)
        self.q("DELETE FROM repo.main.values_t")
        values = (equivalent, changed, "NULL", old, "NULL")
        self.q("INSERT INTO repo.main.values_t VALUES " + ",".join(f"({i},{v})" for i, v in enumerate(values, 1)))
        tip = self.commit("after " + name)
        populate(self.q, "before_values", typ, old, equivalent, changed, False)
        populate(self.q, "after_values", typ, old, equivalent, changed, True)
        diff = f"differential_vcs_diff({sql(base)}, {sql(tip)}, 'values_t')"
        self.assertEqual(self.q(f"SELECT change_type, json_extract_string(old_row,'$.id') FROM {diff} ORDER BY 2"),
                         expected(self.q, "before_values", "after_values"))
        # Native SQL validates both pinned snapshots, independently of diff.
        self.call("differential_vcs_attach", base, "old")
        self.call("differential_vcs_attach", tip, "new")
        for alias, oracle in [("old", "before_values"), ("new", "after_values")]:
            self.assertEqual(self.q(f"""
                SELECT count(*) FROM {alias}.main.values_t a FULL JOIN {oracle} b USING(id)
                WHERE a.id IS NULL OR b.id IS NULL OR a.v IS DISTINCT FROM b.v
            """), [("0",)])
        # Round-trip diff payloads through their original SQL type. JSON null
        # denotes SQL NULL in scalar fields; test SQL NULL vs non-NULL.
        extract = "json_extract" if nested else "json_extract_string"
        for side, oracle in [("old", "before_values"), ("new", "after_values")]:
            self.assertEqual(self.q(f"""
                SELECT count(*) FROM {diff} d JOIN {oracle} o
                ON CAST(json_extract_string(d.{side}_row,'$.id') AS INTEGER)=o.id
                WHERE CASE WHEN json_type(d.{side}_row,'$.v')='NULL' THEN NULL
                      ELSE CAST({extract}(d.{side}_row,'$.v') AS {typ}) END
                      IS DISTINCT FROM o.v
            """), [("0",)])

    def test_composite_key_collision_and_key_change(self):
        self.q("CREATE TABLE repo.main.t(a VARCHAR,b VARCHAR,c DECIMAL(38,0),v INTEGER,PRIMARY KEY(a,b,c))")
        self.q("INSERT INTO repo.main.t VALUES ('a|b','c',9007199254740993,1),('a','b|c',9007199254740993,2)")
        base = self.commit("keys")
        self.q("UPDATE repo.main.t SET v=3 WHERE a='a|b'")
        self.q("UPDATE repo.main.t SET c=9007199254740994 WHERE a='a'")
        tip = self.commit("keys changed")
        self.assertEqual(self.q(f"""SELECT change_type,json_extract_string(old_row,'$.a'),
            json_extract_string(old_row,'$.c'),json_extract_string(new_row,'$.a'),
            json_extract_string(new_row,'$.c')
            FROM differential_vcs_diff({sql(base)},{sql(tip)},'t') ORDER BY 1"""),
            [("delete","a","9007199254740993",None,None),
             ("insert",None,None,"a","9007199254740994"),
             ("update","a|b","9007199254740993","a|b","9007199254740993")])

    def test_json_null_distinct_from_sql_null(self):
        self.q("CREATE TABLE repo.main.t(id INTEGER PRIMARY KEY,v JSON)")
        self.q("INSERT INTO repo.main.t VALUES (1,NULL),(2,'null'::JSON)")
        base = self.commit("SQL versus JSON null")
        self.q("UPDATE repo.main.t SET v=CASE WHEN id=1 THEN 'null'::JSON ELSE NULL END")
        tip = self.commit("swap nulls")
        self.assertEqual(self.q(f"""SELECT json_extract_string(old_row,'$.id') FROM
            differential_vcs_diff({sql(base)},{sql(tip)},'t') ORDER BY 1"""), [("1",),("2",)])
        self.assertEqual(self.q(f"""SELECT json_extract_string(old_row,'$.id'),
            list_contains(old_sql_nulls,'v'),list_contains(new_sql_nulls,'v')
            FROM differential_vcs_diff({sql(base)},{sql(tip)},'t') ORDER BY 1"""),
            [("1","true","false"),("2","false","true")])
        self.call("differential_vcs_attach", base, "old")
        self.assertEqual(self.q("SELECT id,v IS NULL FROM old.main.t ORDER BY id"), [("1","true"),("2","false")])
        self.assertEqual(self.q("SELECT id,v IS NULL FROM repo.main.t ORDER BY id"), [("1","false"),("2","true")])

    def test_collation_and_nested_null_multiset(self):
        self.q("CREATE TABLE repo.main.bag(s VARCHAR COLLATE NOCASE, v INTEGER[])")
        self.q("INSERT INTO repo.main.bag VALUES ('A',[1,NULL]),('A',[1,NULL]),(NULL,NULL)")
        base = self.commit("bag")
        self.q("DELETE FROM repo.main.bag")
        self.q("INSERT INTO repo.main.bag VALUES ('a',[1,NULL]),(NULL,NULL),(NULL,[])")
        tip = self.commit("bag edits")
        # Case-insensitive SQL grouping determines multiplicity; NULL list
        # and empty list must never collapse to the same value.
        self.assertEqual(self.q(f"""SELECT change_type,count(*) FROM
            differential_vcs_diff({sql(base)},{sql(tip)},'bag') GROUP BY 1 ORDER BY 1"""),
            [("delete","1"),("insert","1")])


def case_test(case):
    def run(self):
        self.check_type(*case)
    return run


for case in CASES:
    setattr(TypedDiff, "test_type_" + case[0], case_test(case))
