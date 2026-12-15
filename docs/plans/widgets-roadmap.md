# Plan: widgets nuevos y batería de contrato

Estado: redactado, sin empezar. La aplicación que lo guía es un editor de widgets como Qt Designer. Sigue a [widgets-size-policy.md](widgets-size-policy.md), que dejó el
modelo de tamaño de Qt completo, y se apoya en [../guides/widget-layout-testing.md](../guides/widget-layout-testing.md)
y [../guides/qt-parity.md](../guides/qt-parity.md).

## Objetivo

Que cada widget, antiguo o nuevo, pase la misma batería de tests antes de darlo por hecho, y que un widget que
no esté en la batería rompa el build. Así los fallos que se encuentren una vez (un `Label` multilínea con la
altura de una línea, una tabla que no hace scroll, un hijo que se pisa con el vecino) se buscan en todos los
widgets, no solo en el que los destapó.

Una batería no garantiza que no haya fallos. Garantiza que el contrato común se cumple y que cada fallo nuevo
entra como test para todos. El comportamiento propio de cada widget (qué hace una `ComboBox` al elegir, cómo
edita una `TableView`) sigue necesitando sus tests, y la batería no los sustituye.

## Aplicación que lo guía: un editor de widgets

El destino es un editor de pantallas como Qt Designer, que corra en escritorio y en web con emscripten. Eso decide el
orden de las fases y recorta la lista: se construye lo que el editor necesita, y el resto espera. El editor pide
cuatro piezas que hoy no existen:

1. **Un modelo de elementos con árbol** (`AbstractItemModel`) para el inspector de objetos, la paleta de widgets y las
   propiedades agrupadas. Hoy `ModelIndex` es `(fila, columna, AbstractTableModel*)`, sin padre ni id interno, y los
   signals de filas no llevan el padre.
2. **Metadatos de los widgets.** C++ no tiene reflexión. Por cada clase hace falta una fábrica, la lista de
   propiedades con su tipo, getter, setter y valor por defecto, las señales, y si es contenedor.
3. **Un modelo de documento separado de los widgets vivos.** El editor modifica un árbol de datos (clase, nombre,
   propiedades, hijos) y los widgets se construyen a partir de él. Así el deshacer, guardar en JSON y la vista previa
   salen del mismo sitio, y es el árbol que enseña el inspector.
4. **Una superficie de diseño.** Los widgets de ImGui reaccionan a la entrada, así que en modo diseño hay que
   interceptarla. Para seleccionar, `checkLayout` ya registra el rectángulo de cada widget (`LayoutRecorder`), y eso
   puede servir como detección de clic.

## Qué hay hoy

| Widget | Tests propios | Con entrada simulada | Observación |
|---|---|---|---|
| `PushButton` | 3 | sí | pocos tests |
| `CheckBox` | 5 | no (1 de Test Engine) | |
| `RadioButton` | 15 | sí | |
| `Label` | 9 | no | |
| `LineEdit` | 18 | sí (+1 de Test Engine) | |
| `TextEdit` | 10 | sí | |
| `SpinBox` | 19 | sí | |
| `Slider` | 10 | sí | |
| `ProgressBar` | 10 | no | no tiene gesto |
| `ComboBox` | 10 | **no** | se elige con el ratón y no hay test que lo haga |
| `TableView` | 25 | sí | |
| `Tabs` | 7 | sí | |
| `ScrollArea` | 20 | sí | |
| `Splitter` | 15 | sí | |
| `Window` | 17 | 1 | |
| `MessageBox` | 7 | **no** | |
| `DataWidgetMapper` | 10 | no | no se dibuja |
| `StackedWidget` | **ninguno propio** | no | solo lo cubren las matrices de layout y los ejemplos |
| `FileOpenButton`, `FileSaveButton` | **ninguno propio** | no | solo las matrices de layout |

Lo que ya es común a todos: la matriz de layouts (`factories()` en `LayoutCheckTests.cpp`, con el test de control
`WidgetLayoutCoverage` que falla si una cabecera no está), la de políticas de tamaño, el mínimo exacto y las
pantallas de los ejemplos. Lo que no es común: el ciclo de vida, el render estable, oculto y deshabilitado, los
IDs de ImGui, la entrada simulada y las señales. Cada fichero lo prueba, o no, a su manera.

## La batería de contrato

Cada punto es un test que recorre todos los widgets registrados. "Existe" quiere decir que hoy ya corre sobre
todos.

| # | Regla | Cómo se prueba | Hoy |
|---|---|---|---|
| B1 | **Ciclo de vida.** Se construye con y sin padre. Borrar el padre borra el hijo. Cambiar de padre funciona. | Test genérico, y el job `asan-ubsan` ya existente busca las fugas. | falta como genérico; `asan-ubsan` solo ve las fugas de lo que los tests ya ejecutan |
| B2 | **Render estable.** Tres frames seguidos no dan error de ImGui. Sin contexto, los hints devuelven 0 y no caen. | Harness con la comprobación de errores de ImGui activa. | falta como genérico |
| B3 | **Oculto y deshabilitado.** Oculto no se pinta, no ocupa espacio ni espaciado. Deshabilitado no cambia de estado ni emite señales ante la entrada. Hereda del padre. | Entrada simulada, y `checkLayout` con el widget oculto. | parcial: oculto en el motor de layouts y habilitado heredado del padre en `WidgetTests`; falta la entrada con el widget deshabilitado |
| B4 | **Tamaños.** `0 ≤ mínimo ≤ hint`. Estables entre frames. `renderWidgetConstrained` con 0, 1 y un tamaño enorme no cae ni da incidencias. La política por defecto es la de Qt. | Genérico. | parcial: `MinimumSizeTests` y `SizePolicyTests`; los tamaños extremos faltan |
| B5 | **En un layout.** Pares en `VBox`, `HBox`, `FormLayout`, `Splitter`, bajo las siete políticas, con el mínimo exacto. | `checkLayout`. | **existe** |
| B6 | **IDs.** Dos instancias iguales, en el mismo layout o en dos ventanas, responden por separado. | Clic en la segunda, y solo cambia la segunda. | falta |
| B7 | **Gesto principal.** Cada widget declara su gesto (clic, tecla, arrastre, rueda, o ninguno). El test lo ejecuta con el harness y espera la señal una vez. | Registro con el gesto y la señal. | parcial: cada fichero a su manera; faltan `ComboBox`, `MessageBox`, `CheckBox` |
| B8 | **Señales como Qt.** Se emite solo si el valor cambia, y no en cada frame. | Cambiar a lo mismo no emite. | falta como genérico |
| B9 | **Texto.** Vacío, muy largo, UTF-8 de varios bytes, saltos de línea. El hint lo sigue y el layout no da incidencias. | Variantes del texto de la fábrica. | falta; el `Label` multilínea fue un fallo real de esta clase |
| B10 | **Escala.** Con `FontGlobalScale` a 0,75 y a 1,5 la B4 y la B5 no dan incidencias. | Repetir con la escala cambiada. | falta; los mínimos son múltiplos del alto de marco, así que es un riesgo real |
| B11 | **Ejemplo y documentación.** El widget sale en una pantalla de `examples/widgets/screens` y tiene documentación Doxygen. | Test de control sobre las cabeceras. | falta |
| B12 | **Modelos** (solo vistas). Modelo vacío, una fila, 100 000 filas (solo se pintan las visibles), cambios del modelo durante el render, selección tras borrar filas. | Modelos de prueba. | parcial en `TableView`; el resto del grupo no existe |
| B13 | **Propiedades** (cuando exista el registro de metadatos). Poner y leer devuelve lo mismo. El valor por defecto es el del constructor. Guardar y cargar da el mismo widget. | Test genérico sobre las propiedades declaradas. | no existe: depende de la fase 7 |

### Cómo se hace obligatoria

- Un registro único, `WidgetContract.h`, con un `WidgetCase` por widget: nombre, fábrica, variantes de texto,
  gesto principal y señal que emite. Sustituye a `factories()` y lo amplía.
- El test de control actual (`WidgetLayoutCoverage`) pasa a exigir que cada cabecera de widget esté en el registro
  o en la lista de excluidos con un motivo. Sin esto, añadir un widget no añade ningún test, que es justo lo que
  no queremos.
- Cada regla nueva que se encuentre en un fallo real entra como un punto B más, y se ejecuta sobre todos.

### Presupuesto de tiempo

La regla de este repo es que los tests tarden menos de un minuto. La matriz de pares es lo caro: 169 pares tardan
3,3 s en `verticalPairs` y otros 3,3 s en `horizontalPairs`, y crece con el cuadrado del número de widgets. Con 25
widgets serían unos 12 s cada una. Hay que decidir, al llegar a esa cifra, si se muestrean los pares (cada
widget con un conjunto fijo de compañeros) en vez de recorrerlos todos. Se mide en la fase 0 y se anota aquí.

## Definición de hecho de un widget nuevo

1. El test que falla va primero, como siempre.
2. Está en el registro, con su gesto y su señal, y pasa B1 a B11 (B12 si es una vista).
3. Tiene sus tests propios del comportamiento que solo él tiene.
4. Sale en una pantalla de ejemplo y esa pantalla pasa `ExampleScreenTests`.
5. Pasa en el build normal, en el headless sin pantalla y en el job de sanitizers.
6. Tiene su fila en `qt-parity.md` si copia una regla de Qt, y la diferencia con Qt anotada si la hay.
7. Si Qt tiene una política por defecto para esa clase, se verifica en el código fuente de Qt, no de memoria.

## Fases

### 0. La batería y los widgets que ya hay

- [ ] Registro `WidgetContract.h` y test de control ampliado.
- [ ] B1 a B4 y B6 a B11 sobre los widgets de hoy. Cada fallo que salga se arregla con su test.
- [ ] Tests propios que faltan: `StackedWidget`, `FileOpenButton`, `FileSaveButton`, la selección de `ComboBox`,
      `MessageBox` con entrada simulada y más casos de `PushButton`.
- [ ] Medir el tiempo del suite y de la matriz de pares, y anotar aquí la decisión sobre el muestreo.

### 1. `GridLayout`

Es el hueco más notable. Reparte con el mismo motor, por filas y por columnas.

- [ ] Batería de layout, aparte de la de widget: reparto por política en cada eje, celdas que ocupan varias
      filas o columnas, celdas vacías, un widget oculto, stretch por fila y por columna, mínimo igual a la suma de
      los mínimos, y espaciado.
- [ ] Verificar `QGridLayout` en el código de Qt antes de escribirlo, como se hizo con `QFormLayout`.

### 2. Contenedores y entrada simple

- [ ] `GroupBox` (título y borde, contenedor de un layout) y `Separator`/`Frame`.
- [ ] `DoubleSpinBox`.

### 3. `AbstractItemModel`

Un modelo base con árbol, del que deriva `AbstractTableModel`, como en Qt. Rompe la API de `Core`, y los usuarios
son `TableView`, `DataWidgetMapper`, `SqlTableModel`, los ejemplos, `webclient-main.cpp` y sus tests.

- [ ] Verificar `QAbstractItemModel` en el código de Qt antes de escribirlo: `index(fila, columna, padre)`,
      `parent`, `hasChildren`, el id interno, y el protocolo de las señales.
- [ ] `ModelIndex` con padre e id interno. `AbstractTableModel` pasa a ser un modelo plano, con padre siempre
      inválido. Las señales de filas y columnas llevan el padre.
- [ ] Sin índices persistentes al principio, que es la parte cara de Qt: las vistas guardan la selección por id.
- [ ] Migrar `TableView`, `DataWidgetMapper`, `SqlTableModel`, los ejemplos y `webclient-main.cpp`. Los tests
      actuales de `TableView` (25) y de `AbstractTableModel` son la red: tienen que pasar sin cambiar su comportamiento.
- [ ] Tests del modelo con árbol: insertar y quitar con padre, mover, vaciar, índices de otro modelo y de otro padre.

### 4. Vistas de datos

- [ ] `ListView`, con B12.
- [ ] `TreeView`, con B12, expandir y contraer, y selección por id.
- [ ] Editores por tipo en las celdas (casilla, número, lista, color), para el editor de propiedades. No he
      comprobado si `TableView` tiene delegados: si no, se añaden aquí.

### 5. Menús, barras y acciones

El editor necesita deshacer y rehacer, atajos y barras de herramientas.

- [ ] Un sistema de acción (texto, atajo, estado, señal) como `QAction`, y atajos de teclado.
- [ ] `MenuBar` y `Menu`, `ToolBar` y `ToolButton`, `StatusBar`.
- [ ] Una pila de comandos para deshacer y rehacer, probada sin ventana.

### 6. Arrastrar y soltar

- [ ] Comprobar qué ofrece ImGui y qué hay envuelto, y decidir la API. Hace falta para arrastrar un widget de la
      paleta al diseño y para moverlo dentro de él.

### 7. Metadatos de los widgets

- [ ] Un registro por clase: fábrica, propiedades (tipo, getter, setter, valor por defecto, rango), señales y si es
      contenedor. Las declaran los propios widgets, para que no se desincronicen.
- [ ] B13 sobre todas las propiedades declaradas.
- [ ] Un test de control: cada widget del registro de la batería tiene sus metadatos o un motivo para no tenerlos.

### 8. Modelo de documento y JSON

- [ ] El árbol de datos de una pantalla, con su `AbstractItemModel` para el inspector.
- [ ] Guardar y cargar en JSON con la librería `Json` que ya existe. Un cargador que construye los widgets reales.
- [ ] Tests de ida y vuelta: documento, widgets, documento y JSON, y que dos cargas den el mismo resultado.
- [ ] Un fichero JSON por cada pantalla de `examples/widgets/screens` como prueba de que el formato las expresa.

### 9. Hito 1: visor de pantallas

Cargar un JSON, construir la pantalla y mostrarla, con el inspector de objetos de solo lectura. Aún no se edita nada,
y sirve para comprobar el documento, los metadatos y el modelo con árbol de principio a fin.

- [ ] Pantalla del visor, con `ExampleScreenTests` sobre ella.

### 10. El editor

- [ ] Superficie de diseño: selección por clic (con los rectángulos del `LayoutRecorder`), asas para mover y
      redimensionar, soltar desde la paleta dentro de un layout.
- [ ] Editor de propiedades con los editores por tipo de la fase 4.
- [ ] Edición de layouts: meter un widget en un layout, romper un layout, estiramientos y márgenes.
- [ ] Cada edición es un comando de la pila de deshacer, y los tests la ejecutan sobre el documento sin ventana.
- [ ] Vista previa de la pantalla con los widgets reales, y comprobación con `checkLayout` de lo que se está diseñando.

### 11. El resto

- [ ] `Date/TimeEdit`, `Dial`, `ScrollBar` suelta, diálogos de entrada y de color, imagen en un `Label`,
      `TextBrowser`, tooltips y `Dock`. Entran si el editor los necesita.

Las fases 4 a 11 son una estimación. Cada una se vuelve a recortar al terminar la anterior.

## Decisiones

Tomadas:

1. **La aplicación es un editor de widgets como Qt Designer.** Guía el orden de las fases.
2. **Se añade un `AbstractItemModel` común**, del que deriva `AbstractTableModel`. Los detalles se verifican contra
   el código de Qt al empezar la fase 3.

Abiertas:

3. **GridLayout y el editor.** La fase 1 es anterior al editor a propósito: un editor sin rejilla se queda corto,
   pero si se prefiere empezar antes el visor, la rejilla puede pasar después del hito 1.
4. **Teclado y foco.** No he comprobado si hay atajos, foco con tabulador o un sistema de acciones. Si no los hay,
   la fase 5 se vuelve más grande, y también la B7, porque el gesto principal de muchos widgets es una tecla.
5. **Formato del documento.** JSON con la librería `Json` del repo. Si se quiere compatibilidad con los `.ui` de Qt,
   es un tema aparte y no entra aquí.
6. **Dónde vive el editor.** Como ejecutable en `examples`, o como una app aparte en `standalone`. No cambia el
   plan, pero sí los CMake.
7. **Accesibilidad.** ImGui no la da. Si hace falta, es un tema aparte.
8. **Muestreo de la matriz de pares.** Se decide en la fase 0 con la medida real.
