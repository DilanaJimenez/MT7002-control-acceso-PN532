# Acceso F3 — página web del sistema de control de acceso

Página web del sistema domótico de control de acceso del Laboratorio F3 (MT7002 Sensores y Actuadores, TEC).

## Cómo funciona

1. El PN532 emula una etiqueta NFC con un enlace que cambia en cada lectura:
   `https://SU-PROYECTO.web.app/abrir?p=F3&n=CODIGO`
2. Al leer la etiqueta, el ESP32 publica ese código en la base de datos (`puertas/F3`). El código sirve **una sola vez** y vence en **120 s**.
3. El celular abre la página. La persona inicia sesión, o se registra la primera vez, y toca **Abrir puerta**.
4. La página guarda el ingreso en `accesos` con fecha y hora del servidor y marca el código como usado. Las dos escrituras ocurren juntas: si una falla, no se guarda ninguna.
5. El ESP32 ve el ingreso pendiente, activa el solenoide 3 s y lo marca como `abierto`. La página muestra “¡Puerta abierta!”.

Tecnología: Firebase Authentication (correo y contraseña), Cloud Firestore y Firebase Hosting. Todo funciona en el plan gratuito **Spark**, sin tarjeta.

## Archivos

| Archivo | Para qué sirve |
|---|---|
| `public/index.html` | Todas las pantallas: puerta, inicio de sesión, registro, verificación, mi cuenta, administración y soporte |
| `public/css/estilos.css` | Diseño (adaptado a celular, con foco visible y menos movimiento si el sistema lo pide) |
| `public/js/app.js` | Lógica de la página |
| `public/js/config.js` | **Aquí se pegan los datos del proyecto de Firebase** |
| `firestore.rules` | Reglas de seguridad. **Son las que protegen los datos** |
| `firestore.indexes.json` | Índices que necesitan las consultas |
| `firebase.json` | Configuración del hosting y encabezados de seguridad |

---

## Configuración paso a paso

### 1. Requisitos
1. Instalar **Node.js LTS** desde nodejs.org.
2. En una terminal, instalar las herramientas de Firebase:
   ```
   npm install -g firebase-tools
   ```

### 2. Crear el proyecto en Firebase
1. Entrar a https://console.firebase.google.com con una cuenta de Google.
2. **Agregar proyecto**, por ejemplo `acceso-f3-tec`. Google Analytics no hace falta.
3. Anotar el **ID del proyecto**, que aparece debajo del nombre.

### 3. Activar el inicio de sesión
1. **Compilación > Authentication > Comenzar**.
2. Pestaña **Método de acceso** > **Correo electrónico/contraseña** > Habilitar > Guardar.
3. Pestaña **Plantillas** > ícono de idioma > **Español**, para que los correos de verificación y recuperación lleguen en español.

### 4. Crear la base de datos
1. **Compilación > Firestore Database > Crear base de datos**.
2. Elegir **modo de producción**. Las reglas reales se suben en el paso 6.
3. Ubicación: `us-central1` o la que prefieran. **No se puede cambiar después.**

### 5. Conectar la página con el proyecto
1. **Configuración del proyecto** (engranaje) > **Tus apps** > ícono **</>** (Web).
2. Nombre: `acceso-f3-web`. No marcar Hosting aquí. **Registrar app**.
3. Copiar el objeto `firebaseConfig` que aparece y pegarlo en `public/js/config.js`.
4. En el mismo archivo, cambiar `CORREO_SOPORTE` por el correo del grupo.
5. En `.firebaserc`, cambiar `PEGAR_ID_DEL_PROYECTO` por el ID del paso 2.

> Los datos de `firebaseConfig` **no son secretos**: identifican el proyecto. Lo que protege la información son las reglas de `firestore.rules`.

### 6. Publicar
En una terminal, dentro de esta carpeta:
```
firebase login
firebase deploy
```
Al terminar aparece la dirección, por ejemplo `https://acceso-f3-tec.web.app`. Ese dominio queda autorizado automáticamente para el inicio de sesión.

### 7. Crear la cuenta de administración
1. Abrir la página y registrarse normalmente con un correo del TEC.
2. Confirmar el correo.
3. En la consola: **Firestore > usuarios >** el documento de esa persona > cambiar `rol` de `usuario` a `admin`.
4. Recargar la página: aparece **Administración** en el menú.

### 8. Crear la cuenta del ESP32
1. **Authentication > Usuarios > Agregar usuario**. Correo, por ejemplo, `lector-f3@acceso-f3.com` (no tiene que existir) y una contraseña larga. Anotar el **UID** que se genera.
2. **Firestore > Iniciar colección** `usuarios` (o abrirla si ya existe) > **Agregar documento** con ID = ese UID y estos campos:

   | campo | tipo | valor |
   |---|---|---|
   | nombre | string | Lector F3 |
   | rol | string | dispositivo |
   | activo | boolean | true |

3. En **Configuración del proyecto > General**, anotar la **Clave de API web**. El ESP32 la necesita para iniciar sesión.

---

## Probar sin el ESP32

Sirve para revisar la página antes de programar el ESP32.

1. En **Firestore**, crear la colección `puertas` con un documento de ID `F3` y estos campos:

   | campo | tipo | valor |
   |---|---|---|
   | codigo | string | PRUEBA1 |
   | usado | boolean | false |
   | entregado | timestamp | la fecha y hora actuales |

2. **Antes de que pasen 2 minutos**, abrir en el celular:
   `https://SU-PROYECTO.web.app/abrir?p=F3&n=PRUEBA1`
3. Iniciar sesión y tocar **Abrir puerta**. Resultados esperados:
   - Aparece “Ingreso registrado. Esperando que el lector abra la puerta…”.
   - A los 15 s aparece “el lector no respondió” (normal, porque no hay ESP32).
   - En Firestore, `puertas/F3.usado` pasa a `true` y aparece un documento nuevo en `accesos`.
4. Abrir **el mismo enlace otra vez**: debe decir “Este enlace ya se usó o venció”.
5. Poner `usado` en `false`, esperar más de 2 minutos y probar: debe rechazarlo por vencido.

---

## Lo que tiene que hacer el ESP32 (siguiente paso)

1. **URL emulada:** `https://SU-PROYECTO.web.app/abrir?p=F3&n=` + código. Se recomiendan **8 caracteres** (A–Z, 2–9).
2. **Al iniciar:** iniciar sesión con la cuenta del dispositivo (API REST de Firebase Auth) y renovar el token cada hora.
3. **Cada vez que un celular lee la etiqueta:**
   1. Escribir en `puertas/F3`: `codigo` = el código que se acaba de leer, `usado` = false y `entregado` = hora del servidor (transformación `REQUEST_TIME` de la API REST).
   2. Cargar un código nuevo en la emulación.
4. **Cada 1 s aproximadamente:** consultar `accesos` donde `puerta == "F3"` y `estado == "pendiente"`, ordenado por `fecha`.
5. **Por cada acceso pendiente reciente:** activar el solenoide 3 s y LED verde, y actualizar el documento con `estado = "abierto"` y `fechaApertura` = hora del servidor. Si falla, poner `estado = "error"`.

---

## Requisitos cubiertos

| Requisito | Cómo se cumple |
|---|---|
| Enlace que cambia | Código nuevo en cada lectura, de un solo uso, vence en 120 s (lo valida `firestore.rules`, no la página) |
| Inicio de sesión con correo del TEC | Solo `@estudiantec.cr` y `@itcr.ac.cr`, revisado en la página **y** en las reglas |
| Registro obligatorio la primera vez | Nombre completo, carrera o instancia, carné y correo institucional; sin perfil no se puede abrir |
| Correo confirmado | No se puede abrir la puerta hasta confirmar el correo |
| Usuarios en la base de datos | Colección `usuarios` |
| Historial por persona con fecha y hora | Colección `accesos`; cada persona ve sus ingresos en **Mi cuenta** |
| Guardar usuario y contraseña en el celular | Formularios con `autocomplete` correcto: iPhone y Android ofrecen guardarlos. La sesión además queda abierta en ese celular |
| Panel interno | **Administración**: ingresos con filtro de fechas, búsqueda y CSV; usuarios (suspender/activar); solicitudes de soporte |
| Sección de soporte | Preguntas frecuentes y formulario de solicitudes |

## Seguridad

- **Validación en el servidor:** las reglas de Firestore revisan el dominio del correo, la verificación, los datos del perfil, la validez del código y la hora. La página no puede saltárselas.
- **Hora confiable:** la fecha y hora de cada ingreso la pone el servidor (`serverTimestamp`), no el celular.
- **Roles protegidos:** nadie puede darse rol de administración ni reactivarse solo.
- **Bitácora permanente:** los accesos no se pueden borrar desde la web.
- **Código fuera del historial:** el código se quita de la barra de direcciones apenas carga la página y se guarda solo en esa pestaña.
- **Sin inyección de HTML:** los datos de usuarios se muestran como texto, nunca como HTML. El CSV escapa fórmulas para que Excel no las ejecute.
- **Encabezados HTTP:** CSP, `no-referrer`, `nosniff` y HSTS, configurados en `firebase.json`.

**Limitación conocida:** quien lee la etiqueta podría reenviar el enlace a otra persona antes de que pasen 2 minutos. Esa persona igual necesita una cuenta activa, y el ingreso queda registrado a su nombre.

## Problemas comunes

- **“The query requires an index”** en la consola del navegador: correr `firebase deploy --only firestore:indexes` y esperar unos minutos.
- **Errores de “Content Security Policy”** en la consola del navegador: agregar el dominio bloqueado a la línea correspondiente en `firebase.json` y volver a publicar.
- **No llega el correo de verificación:** revisar la carpeta de correo no deseado de Outlook. Si el correo del TEC lo bloquea por completo, para la demo se puede quitar `verificado() &&` de la regla de `accesos` en `firestore.rules` y publicar con `firebase deploy --only firestore:rules`. Eso baja la seguridad, así que hay que mencionarlo en el informe.
- **El iPhone no ofrece guardar la contraseña:** revisar que esté activado **Ajustes > Contraseñas > Autorrelleno**.
