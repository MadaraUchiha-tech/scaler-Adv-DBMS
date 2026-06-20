-- MiniDB Demo Script — Team AnimeLovers
-- Run with: ./build/minidb --db /tmp/demo -f demo.sql
-- ─────────────────────────────────────────────────────────────────────────────

-- 1. Schema creation
CREATE TABLE students (id INT PRIMARY KEY, name VARCHAR, age INT)
CREATE TABLE courses  (id INT PRIMARY KEY, title VARCHAR)
CREATE TABLE enroll   (id INT PRIMARY KEY, student_id INT, course_id INT)

-- 2. Insert data
INSERT INTO students VALUES (1, 'Naruto',  17)
INSERT INTO students VALUES (2, 'Sasuke',  17)
INSERT INTO students VALUES (3, 'Sakura',  17)
INSERT INTO students VALUES (4, 'Kakashi', 30)

INSERT INTO courses VALUES (101, 'Ninjutsu')
INSERT INTO courses VALUES (102, 'Genjutsu')
INSERT INTO courses VALUES (103, 'Taijutsu')

INSERT INTO enroll VALUES (1, 1, 101)
INSERT INTO enroll VALUES (2, 1, 103)
INSERT INTO enroll VALUES (3, 2, 101)
INSERT INTO enroll VALUES (4, 3, 102)

-- 3. Simple SELECT with WHERE (triggers index scan on PK)
EXPLAIN SELECT * FROM students WHERE id = 2
SELECT * FROM students WHERE id = 2

-- 4. Sequential scan (non-PK predicate)
EXPLAIN SELECT * FROM students WHERE age = 17
SELECT name FROM students WHERE age = 17

-- 5. JOIN: which student is enrolled in which course?
SELECT * FROM enroll JOIN students ON enroll.student_id = students.id

-- 6. Transaction: committed transfer
BEGIN
INSERT INTO students VALUES (5, 'Rock Lee', 17)
COMMIT
SELECT * FROM students WHERE id = 5

-- 7. Transaction: aborted insert (row should not appear)
BEGIN
INSERT INTO students VALUES (99, 'Ghost', 0)
ABORT
SELECT * FROM students WHERE id = 99

-- 8. DELETE with WHERE
DELETE FROM students WHERE age = 30
SELECT * FROM students

-- 9. Crash-recovery demo
-- (Run this script twice: first time inserts and "crashes" mid-transaction,
--  second time recovery replays only the committed rows.)
BEGIN
INSERT INTO students VALUES (10, 'Might Guy', 30)
COMMIT
BEGIN
INSERT INTO students VALUES (11, 'Orochimaru', 50)
-- no COMMIT → this row should NOT appear after restart
