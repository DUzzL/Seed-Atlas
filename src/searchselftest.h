#ifndef SEARCHSELFTEST_H
#define SEARCHSELFTEST_H

#include <QString>

// The checks of seed-atlas --search-self-test (see searchselftest.cpp); the
// report goes to @reportPath, or to stdout when it is empty. Returns the exit
// code: 0 when all checks pass.
int runSearchSelfTest(const QString& reportPath);

#endif // SEARCHSELFTEST_H
