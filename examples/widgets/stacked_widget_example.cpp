#include <SNFCore/Application.h>
#include <SNFWidgets/ApplicationNode.h>

#include "screens/ExampleScreens.h"

int main(int argc, char** argv)
{
    snf::Application app(argc, argv);
    snf::widgets::ApplicationNode appNode;
    appNode.setTitle("SNF StackedWidget Example");

    return snf::widgets::examples::runStackedWidgetScreen(&appNode, [&app]() { return app.run(); });
}
