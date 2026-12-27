// The questions about names when ICU has no tables: each answers yes, so that nothing passes because they are missing.
// Linked with the stand-in that ICU builds for its data.

#include <logos/installer/core/Trust.hpp>

#include <unicode/uspoof.h>

#include <iostream>

int main() {
    UErrorCode status = U_ZERO_ERROR;
    uspoof_close(uspoof_open(&status));
    const bool missing = U_FAILURE(status);
    const bool ok = missing && logos::trust::namesLookAlike("Alice", "Bob") && logos::trust::claimsLogos("Alice");
    std::cout << (ok ? "NO_TABLES_OK" : missing ? "NO_TABLES_FAILED" : "NO_TABLES_FAILED: the tables are there") << "\n";
    return ok ? 0 : 1;
}
