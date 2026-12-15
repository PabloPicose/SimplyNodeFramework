#include <SNFCore/Application.h>
#include <SNFWidgets/ApplicationNode.h>

#include "screens/ExampleScreens.h"

int main()
{
    snf::Application app(0, nullptr);
    snf::widgets::ApplicationNode appNode;
    appNode.setTitle("SNF Splitter Example");

    return snf::widgets::examples::runSplitterScreen(&appNode, [&app]() { return app.run(); });
}
