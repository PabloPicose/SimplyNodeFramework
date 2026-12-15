#include <SNFCore/Application.h>
#include <SNFWidgets/ApplicationNode.h>

#include <cstdio>

#include "screens/ExampleScreens.h"

int main()
{
    snf::Application app(0, nullptr);
    snf::widgets::ApplicationNode appNode;
    appNode.setTitle("SNF Table Model Example");
    appNode.initialized.connect([]() { std::printf("SNFWidgets table/model example ready\n"); });

    return snf::widgets::examples::runTableModelScreen(&appNode, [&app]() { return app.run(); });
}
