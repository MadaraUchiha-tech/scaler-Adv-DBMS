-- MiniDB demo (Team AnimeLovers)
-- Run: ./build/minidb --db /tmp/demo -f demo.sql

CREATE TABLE characters (id INT PRIMARY KEY, name VARCHAR, power INT);
CREATE TABLE battles (bid INT PRIMARY KEY, fighter INT);

INSERT INTO characters VALUES (1, 'Naruto', 95);
INSERT INTO characters VALUES (2, 'Sasuke', 94);
INSERT INTO characters VALUES (3, 'Sakura', 70);
INSERT INTO characters VALUES (4, 'Itachi', 97);

INSERT INTO battles VALUES (100, 1);
INSERT INTO battles VALUES (101, 4);

-- full scan
SELECT * FROM characters;

-- point lookup uses the B+Tree index
EXPLAIN SELECT * FROM characters WHERE id = 4;
SELECT name, power FROM characters WHERE id = 4;

-- range scan on the primary key
SELECT * FROM characters WHERE id > 1 AND id <= 3;

-- filter on a non-key column (sequential scan)
SELECT name FROM characters WHERE power > 90;

-- join (optimizer probes the inner table's primary-key index)
EXPLAIN SELECT * FROM battles JOIN characters ON battles.fighter = characters.id;
SELECT * FROM battles JOIN characters ON battles.fighter = characters.id;

-- transaction rollback
BEGIN;
INSERT INTO characters VALUES (5, 'Kakashi', 88);
ABORT;
SELECT * FROM characters WHERE id = 5;

-- transaction commit
BEGIN;
INSERT INTO characters VALUES (6, 'Gaara', 89);
COMMIT;
SELECT * FROM characters WHERE id = 6;

-- primary-key uniqueness is enforced
INSERT INTO characters VALUES (1, 'Clone', 1);
