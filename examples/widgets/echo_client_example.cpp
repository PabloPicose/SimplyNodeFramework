#include <SNFCore/Application.h>
#include <SNFWidgets/ApplicationNode.h>

#include "screens/ExampleScreens.h"

int main(int argc, char** argv)
{
    snf::Application app(argc, argv);
    snf::widgets::ApplicationNode screenNode;  // The node that creates the 'context'
    screenNode.setTitle("SNF Echo client!!");

    return snf::widgets::examples::runEchoClientScreen(&screenNode, [&app]() { return app.run(); });
}
