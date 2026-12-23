// What the tests use that Windows spells differently.
#pragma once
#ifdef _WIN32
#include <cstdlib>
#define setenv(name, value, overwrite) _putenv_s(name, value)
#endif
