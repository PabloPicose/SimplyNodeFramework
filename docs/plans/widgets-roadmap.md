# Plan: widgets nuevos y batería de contrato

Estado: redactado, sin empezar. Sigue a [widgets-size-policy.md](widgets-size-policy.md), que dejó el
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

### 3. Vistas de datos

`Core` solo tiene `AbstractTableModel`. Antes de `ListView` y `TreeView` hay que decidir si se añade un modelo base
común (lista, árbol) o si cada vista usa uno propio. Esa decisión cambia la API de `Core`, y por eso es una pregunta
abierta de abajo.

- [ ] `ListView`, con B12.
- [ ] `TreeView`, con B12 y expandir y contraer.

### 4. Menús, barras y acciones

- [ ] Un sistema de acción (texto, atajo, estado, señal) como `QAction`, y atajos de teclado.
- [ ] `MenuBar` y `Menu`, `ToolBar` y `ToolButton`, `StatusBar`.

### 5. El resto

- [ ] `Date/TimeEdit`, `Dial`, `ScrollBar` suelta, diálogos de entrada y de color, imagen en un `Label`,
      `TextBrowser`, tooltips y `Dock`.

Las fases 3 a 5 son una estimación. Se confirman o se recortan cuando se sepa qué aplicación las necesita.

## Decisiones abiertas

1. **¿Qué aplicación se quiere hacer con esto?** Con eso se recortan las fases 3 a 5. Sin ella, se corre el riesgo de
   escribir widgets que nadie usa y de tener que probarlos igual.
2. **Modelos base para vistas.** ¿Un `AbstractItemModel` común, o uno por vista?
3. **Teclado y foco.** No he comprobado si hay atajos, foco con tabulador o un sistema de acciones. Si no los hay,
   la fase 4 se vuelve más grande, y también la B7, porque el gesto principal de muchos widgets es una tecla.
4. **Accesibilidad.** ImGui no la da. Si hace falta, es un tema aparte y no entra en este plan.
5. **Muestreo de la matriz de pares.** Se decide en la fase 0 con la medida real.
