#include "core/ports.h"

#include <stdlib.h>

void bs_http_response_clear(bs_http_response *response)
{
    free(response->body);
    free(response->error);
    *response = (bs_http_response){0};
}
