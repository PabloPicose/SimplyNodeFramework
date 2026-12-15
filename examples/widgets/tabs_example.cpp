#include <SNFCore/Application.h>
#include <SNFWidgets/ApplicationNode.h>

#include "screens/ExampleScreens.h"

int main()
{
    snf::Application app(0, nullptr);
    snf::widgets::ApplicationNode appNode;
    appNode.setTitle("SNF Tabs Example");

    return snf::widgets::examples::runTabsScreen(&appNode, [&app]() { return app.run(); });
}
