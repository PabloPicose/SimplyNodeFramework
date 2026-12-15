#include <SNFCore/Application.h>
#include <SNFWidgets/ApplicationNode.h>
#include <SNFWidgets/ImGuiDemoWindow.h>

#include "screens/ExampleScreens.h"

int main()
{
    snf::Application app(0, nullptr);
    snf::widgets::ApplicationNode appNode;
    appNode.setTitle("SNF Layouts Example");
    new snf::widgets::ImGuiDemoWindow(&appNode);

    return snf::widgets::examples::runLayoutsScreen(&appNode, [&app]() { return app.run(); });
}
