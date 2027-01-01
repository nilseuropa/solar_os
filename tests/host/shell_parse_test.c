#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "solar_os_shell_parse.h"

static solar_os_shell_parse_result_t parse(char *line, char **argv, int max)
{
    return solar_os_shell_tokenize(line, argv, max);
}

static bool job_secrets(const char *job, char *options, size_t options_len)
{
    if (!strcmp(job, "telnetd")) snprintf(options, options_len, "--password");
    else if (!strcmp(job, "multi")) snprintf(options, options_len, " --pin  --password token");
    else if (!strcmp(job, "short")) snprintf(options, options_len, "--password -p");
    else if (!strcmp(job, "plain")) options[0] = '\0';
    else return false;
    return true;
}

/* What the history keeps for a typed line; NULL when it keeps nothing. */
static const char *history(const char *line, size_t redacted_len)
{
    static char redacted[256];
    char command[256];
    char *argv[16];
    assert(strlen(line) < sizeof(command));
    strcpy(command, line);
    const solar_os_shell_parse_result_t result = parse(command, argv, 16);
    assert(result.error == SOLAR_OS_SHELL_PARSE_OK);
    return solar_os_shell_history_line(line, result.argc, (const char *const *)argv,
                                       job_secrets, redacted, redacted_len);
}

static void check_history(const char *line, const char *expected)
{
    const char *kept = history(line, 256);
    assert(expected ? kept && !strcmp(kept, expected) : !kept);
}

static void test_job_secret_history(void)
{
    /* Lines without a secret keep their original spelling. */
    check_history("ls  'a b'", "ls  'a b'");
    check_history("job start telnetd  2323", "job start telnetd  2323");
    check_history("job start plain --password visible \"\"", "job start plain --password visible \"\"");
    check_history("job stop telnetd", "job stop telnetd");
    check_history("job start telnetd --identity", "job start telnetd --identity");
    check_history("identity password", "identity password");
    check_history("identity password clear", "identity password clear");
    check_history("identity password unexpected-value", NULL);
    check_history("job start telnetd --password", "job start telnetd --password");

    check_history("job start telnetd 2323 --password hunter2", "job start telnetd 2323 --password ****");
    check_history("job start telnetd --password 'two words' 2323", "job start telnetd --password **** 2323");
    check_history("job start telnetd --password=hunter2 '2 3'", "job start telnetd --password=****");
    check_history("job start telnetd \"it's\" '|' 'a\"b' --password x",
                  "job start telnetd \"it's\" \"|\" \"a\\\"b\" --password ****");
    check_history("job start multi --pin 1234 token abc --password x -v",
                  "job start multi --pin **** token **** --password **** -v");
    check_history("session send 2 job start telnetd --password hunter2",
                  "session send 2 job start telnetd --password ****");

    /* A misspelled option still precedes the secret. */
    check_history("job start telnetd --pasword hunter2", "job start telnetd --pasword ****");
    check_history("job start telnetd -Password hunter2", "job start telnetd -Password ****");
    check_history("job start telnetd --port 2323", "job start telnetd --port 2323");

    /* So does an abbreviation. */
    check_history("job start telnetd --pass hunter2", "job start telnetd --pass ****");
    check_history("job start telnetd --p=hunter2 2323", "job start telnetd --p=****");
    check_history("job start telnetd -p hunter2", "job start telnetd -p ****");
    check_history("job start telnetd --passive on", "job start telnetd --passive on");
    check_history("job start telnetd - -- a", "job start telnetd - -- a");

    /* A value typed without its quotes is hidden up to the next option. */
    check_history("job start telnetd --password my hunter2 -v 2323", "job start telnetd --password **** -v 2323");
    check_history("job start telnetd --password=my hunter2 --user bob",
                  "job start telnetd --password=**** --user bob");
    check_history("job start telnetd --password -my hunter2", "job start telnetd --password ****");
    check_history("job start multi --pin 12 34 token a b --password x y",
                  "job start multi --pin **** token **** --password ****");

    /* Quotes around the whole value show where it ends. */
    check_history("job start telnetd --password \"abc\" 2323", "job start telnetd --password **** 2323");
    check_history("job start telnetd --password=\"abc\" 2323", "job start telnetd --password=**** 2323");
    check_history("job start telnetd --password='two words' 2323", "job start telnetd --password=**** 2323");
    check_history("job start telnetd --password=\"a=b\" 2323", "job start telnetd --password=**** 2323");
    check_history("job start telnetd --password \"a\\\"b c\" 2323", "job start telnetd --password **** 2323");
    check_history("job start telnetd --password 'a\\' 2323", "job start telnetd --password **** 2323");
    check_history("job start telnetd --password \"it's\" 2323", "job start telnetd --password **** 2323");
    check_history("job start telnetd --password \"\" 2323", "job start telnetd --password **** 2323");
    check_history("job start telnetd --password \"-x\" 2323", "job start telnetd --password **** 2323");
    check_history("job start telnetd --pass \"abc\" 2323", "job start telnetd --pass **** 2323");
    check_history("  job  start 'telnetd' 'a b'  --password\t'abc'  2323 ",
                  "job start telnetd \"a b\" --password **** 2323");
    check_history("session send 2 job start telnetd --password 'abc' 2323",
                  "session send 2 job start telnetd --password **** 2323");
    check_history("job start multi --pin '12' 34 --password \"x y\" z",
                  "job start multi --pin **** 34 --password **** z");
    check_history("job start multi --pin '12' 34 --password x y",
                  "job start multi --pin **** 34 --password ****");

    /* When the value of another option looks like a secret option, either word
     * may precede the secret, so nothing is kept. */
    check_history("job start telnetd --user --pass \"--password\" hunter2", NULL);
    check_history("job start telnetd --user --pass --password hunter2", NULL);
    check_history("job start telnetd --user --password \"--password\" hunter2", NULL);
    check_history("job start telnetd --user --password --password -hunter2", NULL);
    check_history("job start telnetd --user \"-p\" '--password' \"hunter2\" 2323", NULL);
    check_history("job start telnetd --user --passwrod --password=hunter2", NULL);
    check_history("job start multi --user token \"--pin\" 1234", NULL);
    check_history("session send 2 job start telnetd --user --pass \"--password\" hunter2", NULL);
    check_history("job start telnetd --password --password", NULL);
    check_history("job start telnetd --password --password hunter2", NULL);
    check_history("job start telnetd --password \"hunter2\" --user --pass",
                  "job start telnetd --password **** --user --pass");
    check_history("job start telnetd --user --pass=x --password hunter2",
                  "job start telnetd --user --pass=**** --password ****");
    check_history("job start telnetd --user bob --password \"hunter2\" 2323",
                  "job start telnetd --user bob --password **** 2323");

    /* Quotes around only part of it do not. */
    check_history("job start telnetd --password \"abc\"def ghi", "job start telnetd --password ****");
    check_history("job start telnetd --password abc\"def\" ghi", "job start telnetd --password ****");
    check_history("job start telnetd --password \"abc\"\"def\" ghi", "job start telnetd --password ****");
    check_history("job start telnetd --password \"abc\"\\\" ghi", "job start telnetd --password ****");
    check_history("job start telnetd --password my \"own\" secret", "job start telnetd --password ****");
    check_history("job start telnetd --password a\\ b secret", "job start telnetd --password ****");
    check_history("job start telnetd \"--password=abc\" secret", "job start telnetd --password=****");
    check_history("job start telnetd --password=my\"own\" secret", "job start telnetd --password=****");

    /* A declared short form does not turn other short options into secrets. */
    check_history("job start short -p hunter2 -v 1 -u bob --", "job start short -p **** -v 1 -u bob --");
    check_history("job start short -p=hunter2 --password x", "job start short -p=**** --password ****");

    /* Without a declaration to consult, nothing typed after the name is kept. */
    check_history("job start telnettd --password hunter2", NULL);
    check_history("job start telnettd", "job start telnettd");

    /* Commands on the fixed list keep nothing, also when passed on. */
    check_history("job start meshcore-ble 01:02:03:04:05:06 public 123456", NULL);
    check_history("session send 2 job start meshcore-ble 01:02:03:04:05:06 public 123456", NULL);
    check_history("email configure smtp smtps://smtp.test user app-pass", NULL);
    check_history("radio antenna radio0 external", "radio antenna radio0 external");
    check_history("radio antenna radio0 external 1234", NULL);

    /* A redacted line that does not fit, or cannot be written back, is dropped. */
    assert(!history("job start telnetd 2323 --password x", 38));
    assert(history("job start telnetd 2323 --password x", 39));
    check_history("job start telnetd \"\" --password hunter2", NULL);
    const char *line = "agent ask anything";
    assert(solar_os_shell_history_line(line, 0, NULL, job_secrets, NULL, 0) == line);

    const char *recalled[] = {"2323", "--password", "****"};
    const char *assigned[] = {"--password=****"};
    const char *typed[] = {"--password", "hunter2", "****"};
    assert(!strcmp(solar_os_shell_masked_secret(3, recalled, "--password"), "--password"));
    assert(solar_os_shell_masked_secret(1, assigned, "--password") == assigned[0]);
    assert(!solar_os_shell_masked_secret(3, typed, "--password"));
    assert(!solar_os_shell_masked_secret(3, recalled, ""));
    const char *followed[] = {"--password", "****", "2323"};
    assert(solar_os_shell_masked_secret(3, followed, "--password") == followed[0]);
    const char *ambiguous[] = {"--user", "--pass", "--password", "****"};
    assert(solar_os_shell_masked_secret(4, ambiguous, "--password") == ambiguous[2]);
    const char *repeated[] = {"--user", "--password", "--password", "****"};
    assert(solar_os_shell_masked_secret(4, repeated, "--password") == repeated[2]);
    const char *abbreviated[] = {"-p", "****", "2323"};
    assert(solar_os_shell_masked_secret(3, abbreviated, "--password") == abbreviated[0]);
    assert(solar_os_shell_masked_secret(3, abbreviated, "--password -p") == abbreviated[0]);
    assert(!solar_os_shell_masked_secret(2, recalled, "--password"));
    assert(!solar_os_shell_masked_secret(0, NULL, "--password"));
}

int main(void)
{
    char *argv[8];

    char quoted[] = "curl \"https://example.test/a b\" 'literal value'";
    solar_os_shell_parse_result_t result = parse(quoted, argv, 8);
    assert(result.error == SOLAR_OS_SHELL_PARSE_OK);
    assert(result.argc == 3);
    assert(strcmp(argv[1], "https://example.test/a b") == 0);
    assert(strcmp(argv[2], "literal value") == 0);

    char escaped[] = "echo one\\ two";
    result = parse(escaped, argv, 8);
    assert(result.error == SOLAR_OS_SHELL_PARSE_OK);
    assert(result.argc == 2);
    assert(strcmp(argv[1], "one two") == 0);

    char unterminated[] = "echo \"unfinished";
    result = parse(unterminated, argv, 8);
    assert(result.error == SOLAR_OS_SHELL_PARSE_UNTERMINATED_DOUBLE_QUOTE);

    char dangling[] = "echo trailing\\";
    result = parse(dangling, argv, 8);
    assert(result.error == SOLAR_OS_SHELL_PARSE_DANGLING_ESCAPE);

    char operator_line[] = "status && reboot";
    result = parse(operator_line, argv, 8);
    assert(result.error == SOLAR_OS_SHELL_PARSE_UNSUPPORTED_OPERATOR);
    assert(strcmp(result.operator_text, "&&") == 0);

    char quoted_operator[] = "echo \"|\"";
    result = parse(quoted_operator, argv, 8);
    assert(result.error == SOLAR_OS_SHELL_PARSE_OK);
    assert(strcmp(argv[1], "|") == 0);

    char url_query[] = "curl https://example.test/?a=1&b=2";
    result = parse(url_query, argv, 8);
    assert(result.error == SOLAR_OS_SHELL_PARSE_OK);

    char too_many[] = "one two three";
    result = parse(too_many, argv, 2);
    assert(result.error == SOLAR_OS_SHELL_PARSE_TOO_MANY_ARGUMENTS);

    static const char * const commands[] = {"status", "stream", "storage"};
    static const char * const ambiguous[] = {"cat", "car"};
    assert(strcmp(solar_os_shell_suggest("statsu", commands, 3), "status") == 0);
    assert(strcmp(solar_os_shell_suggest("STAtus", commands, 3), "status") == 0);
    assert(solar_os_shell_suggest("can", ambiguous, 2) == NULL);
    assert(solar_os_shell_suggest("completely-different", commands, 3) == NULL);

    uint32_t color = 0;
    assert(solar_os_shell_parse_rgb888("#12AbEF", &color));
    assert(color == 0x12abef);
    assert(solar_os_shell_parse_rgb888("12abef", &color));
    assert(color == 0x12abef);
    assert(solar_os_shell_parse_rgb888("0x12ABEF", &color));
    assert(color == 0x12abef);
    assert(!solar_os_shell_parse_rgb888("#fff", &color));
    assert(!solar_os_shell_parse_rgb888("#12abeg", &color));
    assert(!solar_os_shell_parse_rgb888("0x1234567", &color));
    assert(!solar_os_shell_parse_rgb888(NULL, &color));
    assert(!solar_os_shell_parse_rgb888("#123456", NULL));

    char secret_setup[] = "  'messages'\tconfigure community sasl account password";
    result = parse(secret_setup, argv, 8);
    assert(result.error == SOLAR_OS_SHELL_PARSE_OK);
    assert(solar_os_shell_command_has_secrets(result.argc, (const char *const *)argv));
    char chat_secret[] = "/SaSl\tSolarIRC admin \"a password\\\\with'and\\\"quotes\"";
    result = parse(chat_secret, argv, 8);
    assert(result.error == SOLAR_OS_SHELL_PARSE_OK && result.argc == 4);
    assert(!strcmp(argv[3], "a password\\with'and\"quotes"));
    assert(solar_os_shell_command_has_secrets(result.argc, (const char *const *)argv));
    char chat_setup[] = "/'configure'\tSolarIRC sasl admin 'literal \\ value'";
    result = parse(chat_setup, argv, 8);
    assert(result.error == SOLAR_OS_SHELL_PARSE_OK && result.argc == 5);
    assert(!strcmp(argv[4], "literal \\ value"));
    assert(solar_os_shell_command_has_secrets(result.argc, (const char *const *)argv));
    char chat_status[] = "/status";
    result = parse(chat_status, argv, 8);
    assert(!solar_os_shell_command_has_secrets(result.argc, (const char *const *)argv));
    char secret_ble[] = "job start meshcore-ble 01:02:03:04:05:06 public 123456";
    result = parse(secret_ble, argv, 8);
    assert(solar_os_shell_command_has_secrets(result.argc, (const char *const *)argv));
    char reticulum_key[] = "reticulum identity import 00112233";
    result = parse(reticulum_key, argv, 8);
    assert(solar_os_shell_command_has_secrets(result.argc, (const char *const *)argv));
    char reticulum_show[] = "reticulum identity show";
    result = parse(reticulum_show, argv, 8);
    assert(!solar_os_shell_command_has_secrets(result.argc, (const char *const *)argv));
    char ordinary[] = "messages instances";
    result = parse(ordinary, argv, 8);
    assert(!solar_os_shell_command_has_secrets(result.argc, (const char *const *)argv));
    const char *smtp[] = {"email", "configure", "smtp", "smtps://smtp.test", "user", "app-pass"};
    const char *imap[] = {"email", "configure", "imap", "imaps://imap.test", "user", "app-pass"};
    const char *legacy_imap[] = {"email", "configure", "imaps://imap.test", "user", "app-pass"};
    assert(solar_os_shell_command_has_secrets(6, smtp));
    assert(solar_os_shell_command_has_secrets(6, imap));
    assert(solar_os_shell_command_has_secrets(5, legacy_imap));
    assert(!solar_os_shell_command_has_secrets(0, NULL));

    test_job_secret_history();

    puts("shell_parse_test: ok");
    return 0;
}
