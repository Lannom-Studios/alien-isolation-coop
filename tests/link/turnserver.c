// A TURN relay on this PC for run.py: the server of the library libjuice. It reads lines from its input, "add <user>
// <password> <ms>", answers each of them, and ends when the input does.
#include "juice/juice.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char** argv)
{
    juice_server_config_t c;
    char line[1024], user[400], pass[400];
    unsigned long ms;
    juice_server_t* s;
    // The library's log goes to the same output as the answers. It is off unless there is a second argument.
    juice_set_log_level(argc > 2 ? JUICE_LOG_LEVEL_DEBUG : JUICE_LOG_LEVEL_NONE);
    memset(&c, 0, sizeof(c));
    c.bind_address = "127.0.0.1";
    c.external_address = "127.0.0.1";
    c.port = (uint16_t)atoi(argc > 1 ? argv[1] : "3479");
    c.max_allocations = 200;
    c.max_peers = 16;
    c.realm = "test";
    s = juice_server_create(&c);
    if (!s)
    {
        printf("NO SERVER\n");
        return 1;
    }
    printf("UP %u\n", juice_server_get_port(s));
    fflush(stdout);
    while (fgets(line, sizeof(line), stdin))
    {
        juice_server_credentials_t k;
        if (sscanf(line, "add %399s %399s %lu", user, pass, &ms) != 3) continue;
        memset(&k, 0, sizeof(k));
        k.username = user;
        k.password = pass;
        k.allocations_quota = 4;
        printf(juice_server_add_credentials(s, &k, ms) ? "NOT ADDED\n" : "ADDED\n");
        fflush(stdout);
    }
    juice_server_destroy(s);
    return 0;
}
