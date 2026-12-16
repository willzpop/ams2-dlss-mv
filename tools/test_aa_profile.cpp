// test_aa_profile <copy of graphicsconfigdx11.xml> <ss> <smaa> <msaa> <taa>
#include "../src/aa_profile.h"
#include <cstdio>
int wmain(int c, wchar_t **a)
{
    if (c < 6) { printf("path: %ls\n", aa::ConfigPath().c_str()); return 0; }
    printf("Apply = %d\n", aa::Apply(a[1], {_wtoi(a[2]), _wtoi(a[3]), _wtoi(a[4]), _wtoi(a[5])}));
}
