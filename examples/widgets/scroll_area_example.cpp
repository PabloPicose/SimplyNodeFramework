#include <SNFCore/Application.h>
#include <SNFWidgets/ApplicationNode.h>

#include "screens/ExampleScreens.h"

int main()
{
    snf::Application app(0, nullptr);
    snf::widgets::ApplicationNode appNode;
    appNode.setTitle("SNF ScrollArea Example");

    return snf::widgets::examples::runScrollAreaScreen(&appNode, [&app]() { return app.run(); });
}
