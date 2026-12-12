#include "cli/cli.h"
#include "gui/gui.h"

int main(int argc, char **argv)
{
    if (argc > 1)
        return cli_run(argc, argv);
    return gui_run(argc, argv);
}
