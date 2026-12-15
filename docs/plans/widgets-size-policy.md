# Plan: política de tamaño en SNFWidgets (`QSizePolicy`)

Estado: las 7 fases hechas. Las pantallas de `examples/widgets` se revisaron después con `checkLayout` (`ExampleScreenTests.cpp`); salió un fallo real, `Label` con saltos de línea, ya corregido. La 5 se hizo antes que la 3: con todas las políticas en `Preferred`, los layouts con el motor descuadrarían las pantallas. Sigue a [../guides/qt-parity.md](../guides/qt-parity.md): los tamaños mínimos ya están hechos y esto completa el resto del modelo de tamaño de Qt.

## Objetivo

Que cada widget declare cómo puede crecer y encogerse, y que los layouts repartan el espacio como Qt. Hoy el único dato es el stretch que se pasa a `addWidget`, más `sizeHint()` y `minimumSizeHint()`. Faltan la política por widget, el tamaño máximo y los tamaños fijados a mano. Se puede romper la API.

## Cómo lo hace Qt

Lo de esta sección sale de la documentación de Qt 6.12 (`qsizepolicy.html` y `layout.html`), leída para este plan.

- Una política tiene siete valores, y cada uno es una combinación de cuatro banderas: `GrowFlag` (puede crecer más allá de `sizeHint()`), `ShrinkFlag` (puede encogerse por debajo), `ExpandFlag` (quiere el máximo espacio posible) e `IgnoreFlag` (se ignora `sizeHint()`).

| Política | Banderas | Significado |
|---|---|---|
| `Fixed` | ninguna | `sizeHint()` es la única medida válida |
| `Minimum` | Grow | `sizeHint()` es el mínimo; puede crecer |
| `Maximum` | Shrink | `sizeHint()` es el máximo; puede encogerse |
| `Preferred` | Grow, Shrink | `sizeHint()` es lo mejor, pero puede crecer o encogerse |
| `Expanding` | Grow, Shrink, Expand | como `Preferred`, y quiere el espacio sobrante |
| `MinimumExpanding` | Grow, Expand | como `Minimum`, y quiere el espacio sobrante |
| `Ignored` | Grow, Shrink, Ignore | se ignora `sizeHint()`; recibe todo el espacio posible |

- La política se declara por eje (horizontal y vertical). `QWidget` usa `Preferred` por defecto.
- El stretch va de 0 a 255, por eje. Un 2 y un 1 dan al primero el doble de tamaño.
- Un `QBoxLayout` reparte el espacio en este orden:
  1. Cada widget recibe espacio según su política y su `sizeHint()`.
  2. Los widgets con stretch mayor que 0 reciben el sobrante en proporción a su stretch, pero nunca menos que su mínimo.
  3. Los de stretch 0 solo reciben más si nadie más lo quiere, y los `Expanding` van primero.
  4. Un widget con menos que su mínimo recibe su mínimo, y uno con más que su máximo recibe su máximo.
- Un widget con tamaño mínimo explícito usa ese; si no, usa `minimumSizeHint()`. Con el máximo pasa igual.

Lo siguiente sale del código fuente de Qt (`qlayoutengine.cpp`, `qlayoutengine_p.h`, `qlayoutitem.cpp` y `qboxlayout.cpp`, rama `dev` de qtbase), leído para este plan:

- **La política no entra en el reparto de forma directa.** `QBoxLayout::setupGeom` convierte cada elemento en un `QLayoutStruct` con preferido, mínimo, máximo, `expansive` y stretch, y solo después llama a `qGeomCalc`.
  - El **mínimo** (`qSmartMinSize`) es 0 si la política es `Ignored`. Si la política puede encogerse, es `minimumSizeHint()`; si no, el mayor de `sizeHint()` y `minimumSizeHint()`. Se acota por el máximo explícito, y un mínimo explícito mayor que 0 lo sustituye.
  - El **máximo** (`qSmartMaxSize`) es el explícito. Si no hay explícito y la política no puede crecer, es el mayor de `sizeHint()` y `minimumSizeHint()`.
  - `expansive` es verdadero si la política tiene `ExpandFlag` o si el stretch es mayor que 0.
  - El stretch es el del layout; si es 0, el de la política.
  - Un widget oculto es un elemento vacío: tamaño 0 y sin separación.
  - `smartSizeHint()` vale el mínimo cuando el stretch es mayor que 0, y el preferido en otro caso. Por eso un elemento con stretch no reserva su tamaño preferido.
- **`qGeomCalc` tiene tres casos**, y la separación entra en los dos umbrales:
  1. **Espacio menor que la suma de mínimos.** La separación se encoge en proporción. Después se calcula un tope común, empezando por los mínimos más grandes, y cada elemento recibe el menor entre su mínimo y ese tope.
  2. **Espacio entre la suma de mínimos y la de preferidos.** Los elementos con mínimo mayor o igual que su preferido se quedan en el preferido. El resto cede el déficit **a partes iguales**, y el que baja de su mínimo se fija ahí y se repite.
  3. **Espacio mayor que la suma de preferidos.** Los elementos con máximo menor o igual que su preferido se quedan en el preferido. El resto se reparte el sobrante por stretch; si no hay stretch, entre los `expansive`; si tampoco, a partes iguales. Después se repite: los que quedan por debajo de su preferido se fijan en él, y los que pasan de su máximo se fijan en el máximo.
- **El espacio que sobra al final no queda vacío al final.** Se reparte a partes iguales entre los huecos entre elementos y los dos extremos de la cadena. Tres botones `Fixed` en un `QVBoxLayout` alto quedan separados y centrados, no pegados arriba.
- El algoritmo trabaja con enteros y redondea. SNF trabaja con `float` y no redondea.

Las políticas por defecto de cada widget (tabla más abajo) siguen sin estar comprobadas: están en el constructor de cada clase de Qt y se verifican en la fase 5.

## Qué hay hoy en SNF

- `sizeHint()` devuelve 0 en un eje cuando no hay preferencia. `minimumSizeHint()` ya existe y los contenedores lo suman.
- `Layout::addWidget(widget, stretch)` guarda el stretch por elemento. No hay política, ni máximo, ni mínimo fijado a mano.
- `VBoxLayout`: un widget sin stretch recibe su alto preferido; con stretch recibe su parte del sobrante, nunca menos que su mínimo. Sobrante sin stretch queda vacío al final.
- `HBoxLayout`: los anchos salen de los preferidos y se encogen hasta el mínimo. Los hijos se pintan con su alto preferido, no con el alto de la fila.
- `Splitter` tiene `setMinimumSizes()`. `Window` tiene `setMinimumSize()` pero no máximo.

## Diseño

### Tipos y estado de `Widget`

```cpp
enum class SizePolicy { Fixed, Minimum, Maximum, Preferred, Expanding, MinimumExpanding, Ignored };

// Widget
void setSizePolicy(SizePolicy horizontal, SizePolicy vertical);
SizePolicy horizontalPolicy() const;
SizePolicy verticalPolicy() const;

void setMinimumSize(Size size);   // 0 en un eje = sin mínimo explícito
void setMaximumSize(Size size);   // kNoLimit en un eje = sin máximo
void setFixedSize(Size size);     // mínimo = máximo
Size minimumSize() const;         // el explícito, o minimumSizeHint()
Size maximumSize() const;         // el explícito, o sin límite
```

Las banderas se consultan con funciones libres (`canGrow`, `canShrink`, `wantsExpand`, `ignoresHint`) para que el motor no dependa de cómo se guarde la política. El stretch sigue siendo el de `addWidget`, que en Qt también manda sobre el de la política.

### Motor de reparto

Una función pura, sin ImGui, que es un port de `qGeomCalc` a `float`. Recibe los elementos de un eje, el espacio y la separación, y devuelve el tamaño de cada elemento, la separación efectiva y el hueco extra que va entre elementos y en los extremos.

```cpp
struct AxisItem {
    float hint = 0, minimum = 0, maximum = kNoSizeLimit;
    bool expansive = false;
    int stretch = 0;
    bool empty = false;
};
struct Distribution { std::vector<float> sizes; float spacing; float extraGap; };
Distribution distributeSpace(const std::vector<AxisItem>& items, float space, float spacing);
```

Una segunda función, `axisItemFor(widget, eje, stretchDelLayout)`, traduce un widget a un `AxisItem` con las reglas de `qSmartMinSize` y `qSmartMaxSize` de la sección anterior. Los separadores fijos y `addStretch()` son elementos con mínimo 0; el segundo con stretch.

Al ser puras, las dos se prueban con tablas de casos calculados a mano con las reglas de Qt, sin abrir ImGui.

### Dónde se usa

- `VBoxLayout` y `HBoxLayout` llaman al motor en su eje principal. En el eje cruzado, un hijo `Expanding` ocupa todo el alto de la fila y los demás conservan su preferido. Esto corrige el hueco actual de `HBoxLayout`, que pinta los hijos con su alto preferido.
- `FormLayout` usa el motor vertical para sus filas, en vez del reparto propio de esta semana.
- `Window::setMaximumSize()` pasa a `SetNextWindowSizeConstraints`. El máximo del layout **no** llega a la ventana: con la restricción por defecto (`SetDefaultConstraint`) Qt solo fija el mínimo, y el máximo solo se aplica con `SetMaximumSize` o `SetFixedSize` (`qlayout.cpp`, `QLayout::activate`). Esto corrige lo que decía el plan antes de leer el código.
- `ScrollArea` limita el contenido por el máximo del widget.
- `Splitter`, `Tabs` y `StackedWidget` son `Expanding` en los dos ejes. Un panel de `Splitter` ignora la política de su contenido, como en Qt.
- Los layouts colocan los elementos con el hueco extra del motor, así que el sobrante se reparte como en Qt (ver la decisión 4).

### Políticas por defecto

Verificadas en el código de Qt (rama `dev` de qtbase): `qabstractbutton.cpp`, `qlabel.cpp`, `qlineedit_p.cpp`, `qslider.cpp`, `qcombobox.cpp`, `qabstractspinbox.cpp`, `qprogressbar.cpp`, `qabstractscrollarea.cpp`, `qtabwidget.cpp`, `qsplitter.cpp` y `qstackedwidget.cpp`. La política por defecto de `QWidget`, que usa `QStackedWidget`, sale de la documentación de `QSizePolicy`.

| Widget | Horizontal | Vertical | En Qt |
|---|---|---|---|
| `PushButton`, `FileOpenButton`, `FileSaveButton`, `CheckBox`, `RadioButton` | `Minimum` | `Fixed` | igual |
| `Label` | `Preferred` | `Fixed` | vertical `Preferred`: diferencia consciente (decisión 1) |
| `LineEdit`, `Slider`, `ProgressBar` | `Expanding` | `Fixed` | igual (horizontales) |
| `SpinBox` | `Minimum` | `Fixed` | igual |
| `ComboBox` | `Preferred` | `Fixed` | igual |
| `TextEdit`, `TableView`, `ScrollArea` | `Expanding` | `Expanding` | igual |
| `Tabs` | `Expanding` | `Expanding` | igual |
| `StackedWidget` | `Preferred` | `Preferred` | igual |
| `Splitter` horizontal | `Expanding` | `Preferred` | igual; la vertical se transpone |
| `VBoxLayout`, `HBoxLayout`, `FormLayout` | según sus hijos | según sus hijos | igual |

`Slider` y `ProgressBar` de SNF solo son horizontales hoy. En Qt, la orientación vertical transpone la política.

## Decisiones (confirmadas)

1. **`Label` vertical.** En Qt es `Preferred` y el texto queda centrado en el hueco. En SNF el texto se pinta arriba, así que una etiqueta que crece se ve igual pero separa más las filas. Propongo `Fixed` vertical, que es una diferencia consciente con Qt.
2. **Cambio de comportamiento visible.** Hoy el sobrante sin stretch queda vacío. Con las políticas de Qt, una pantalla sin stretch reparte el sobrante entre los widgets que pueden crecer. Propongo aceptarlo, y que la fase 5 revise las pantallas y los ejemplos.
3. **Fuera de alcance:** `heightForWidth` (etiquetas con salto de línea) y `retainSizeWhenHidden`.
4. **Sobrante repartido en huecos (nueva, por el código de Qt).** Si ningún elemento puede crecer, Qt reparte el sobrante entre los huecos y los extremos, así que los widgets quedan separados y centrados. Hoy en SNF quedan pegados arriba. Se implementa como Qt; quien quiera alinear arriba usa `addStretch()`, igual que en Qt. Confirmada al aceptar el plan y aplicada en la fase 3.

## Fases

Cada fase empieza con el test que falla. Los tests de reglas de Qt van en `QtParityTests.cpp` con el patrón de [qt-parity.md](../guides/qt-parity.md).

### 1. Tipos y estado en `Widget`

- [x] Tests: `setSizePolicy` y los getters; `setFixedSize` fija mínimo y máximo; `minimumSize()` usa el explícito y si no `minimumSizeHint()`; `maximumSize()` sin límite por defecto.
- [x] Código: `SizePolicy`, las funciones de banderas y el estado en `Widget`. Sin cambio de comportamiento: la política por defecto reproduce lo de hoy.

### 2. Motor de reparto

- [x] Verificar el algoritmo de Qt contra el código fuente (hecho, ver la sección de Qt).
- [x] Tests de la función pura, por tabla: espacio menor que los mínimos, entre mínimos y preferidos, con sobrante por stretch, por `Expanding`, a partes iguales, con máximos que se alcanzan, `Fixed`, `Ignored`, y separadores.
- [x] Código: `distributeSpace` y `axisItemFor` en un archivo propio dentro de `SNFWidgets`.

### 3. `VBoxLayout` y `HBoxLayout`

- [x] Tests de paridad (`LayoutPolicyTests.cpp`): un `Fixed` nunca crece; un `Minimum` crece pero no encoge; un `Maximum` encoge pero no crece; el stretch manda sobre la política; un `Expanding` recibe el sobrante antes que un `Preferred`; un máximo limita el crecimiento y el resto queda vacío; en una fila, un hijo `Expanding` ocupa el alto de la fila.
- [x] Código: los dos layouts usan el motor (`Layout::renderBox`), y `minimumSizeHint` sale de los mismos elementos del motor (`boxMinimumSize`), así que no pueden divergir.
- [x] Dos diferencias conscientes con `qGeomCalc`, con test cada una:
  - Por debajo de la suma de mínimos, el espaciado no se encoge. Qt lo encoge primero, pero aquí el hijo se pinta a su mínimo y se pisaría con el vecino.
  - Por debajo de la suma de mínimos, una columna deja cada item en su mínimo y el contenido desborda por el final, donde un `ScrollArea` hace scroll o una `Window` crece. Una fila sí encoge, como Qt, porque los widgets aceptan un ancho menor. Los controles tienen alto propio y no encogen en vertical.
- [x] Un espaciador (`addStretch`, `addSpacing`) es un item vacío como en Qt: no añade espaciado propio. `[A, addSpacing(10), B]` deja `espaciado + 10`, un solo espaciado. Verificado en `qboxlayout.cpp`. Un test viejo de mínimos esperaba dos espaciados y se corrigió.
- [x] Un layout anidado expande si alguno de sus widgets expande, salvo que el usuario le dé política propia.

### 4. `FormLayout`

- [x] Tests (`LayoutPolicyTests.cpp`): las filas que no expanden conservan su hint y el sobrante queda abajo; una fila `Expanding` toma el sobrante; la fila es al menos tan alta como una de etiqueta; por debajo de los mínimos las filas conservan su mínimo y desbordan; el mínimo del form cuenta el hint de una fila `Fixed`.
- [x] Código: el reparto de filas usa el motor, con un elemento extra de stretch al final cuando ninguna fila expande, como `QFormLayout` (verificado en `qformlayout.cpp`). El sobrante queda abajo, no centrado como en las cajas. `minimumSizeHint` usa el mismo mínimo que el reparto.

### 5. Políticas por defecto

- [x] Verificar la tabla contra el código de Qt (hecho, ver la tabla corregida).
- [x] Tests: uno por grupo de widgets con su política por defecto.
- [x] Código: cada widget fija su política con `setDefaultSizePolicy`, que respeta la que fije el usuario. Los layouts aún no la leen, así que no cambia nada visible hasta la fase 3.

### 6. Máximos en ventana y áreas de scroll

- [x] Tests: `Window::setMaximumSize` detiene el arrastre del grip, un máximo en un solo eje deja libre el otro, y el máximo del layout no limita la ventana (`WindowTests.cpp`); el contenido de un `ScrollArea` no supera su máximo explícito, un contenido `Fixed` conserva su hint, y un máximo mayor que el viewport no cambia nada (`ScrollAreaTests.cpp`).
- [x] Código: `Window` pasa el máximo explícito a `SetNextWindowSizeConstraints` (un máximo menor que el mínimo cede ante él, como `expandedTo` en Qt). `ScrollArea` acota el contenido con `Layout::axisItem(...).maximum`, el equivalente de `qSmartMaxSize`, ahora público. El contenido sigue anclado arriba a la izquierda.

### 7. Comprobador, guías y demo

- [x] `checkLayout` avisa de un widget mayor que su máximo (`LayoutIssue::Kind::TooLarge`, con tests: máximo explícito, dentro del máximo, y un `Fixed` pintado mayor que su hint).
- [x] La matriz de `LayoutCheckTests` recorre las políticas (`everyWidgetUnderEverySizePolicyFitsInABox`): cada widget bajo las siete, un eje cada vez, en `VBoxLayout` y `HBoxLayout`, con espacio holgado y con el mínimo exacto. `Ignored` solo en el holgado, porque su mínimo es 0 por definición.
- [x] `qt-parity.md` y `widget-layout-testing.md` actualizadas, con una sección de las diferencias conscientes con Qt. La pestaña "7: politicas" de `demo3` (fuera del repositorio) muestra tres columnas: widgets `Fixed` centrados, un `TextEdit` que toma el sobrante, y `Fixed` más `addStretch()` pegados arriba.
