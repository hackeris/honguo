/* The fixture links against the staged Darwin libSystem without a host SDK. */
extern int printf(const char *format, ...);
extern int strcmp(const char *left, const char *right);

int main(int argc, char *argv[])
{
    printf("honguo-darling-main argc=%d\n", argc);
    for (int i = 1; i < argc; ++i) {
        printf("arg%d=<%s>\n", i, argv[i]);
    }
    return argc == 3 && strcmp(argv[1], "honguo") == 0 &&
           strcmp(argv[2], "two words") == 0 ? 23 : 1;
}
