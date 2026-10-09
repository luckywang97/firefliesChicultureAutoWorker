#include "app.h"

int main(void) {
    curl_global_setup();
    int rc = tui_run();
    curl_global_teardown();
    return rc;
}
