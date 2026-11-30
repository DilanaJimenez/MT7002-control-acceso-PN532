// =========================================================
// Acceso F3 — lógica de la página
// Firebase Authentication (correo + contraseña) y Cloud Firestore
// =========================================================

import { initializeApp } from "https://www.gstatic.com/firebasejs/10.12.2/firebase-app.js";
import {
  onAuthStateChanged, signInWithEmailAndPassword, createUserWithEmailAndPassword,
  sendEmailVerification, sendPasswordResetEmail, signOut, initializeAuth, browserSessionPersistence
} from "https://www.gstatic.com/firebasejs/10.12.2/firebase-auth.js";
import {
  getFirestore, doc, getDoc, setDoc, updateDoc, addDoc, collection, query, where, orderBy,
  limit, getDocs, getDocFromServer, serverTimestamp, writeBatch, Timestamp
} from "https://www.gstatic.com/firebasejs/10.12.2/firebase-firestore.js";

import { firebaseConfig, PUERTAS, DOMINIOS, VALIDEZ_CODIGO_S, CORREO_SOPORTE } from "./config.js";

const app = initializeApp(firebaseConfig);
// la sesion dura solo mientras la pestaña este abierta: cada lectura del
// lector abre una pestaña nueva, entonces siempre se pide correo y contraseña
// (el iPhone los llena solo si se guardaron en el Llavero)
const auth = initializeAuth(app, { persistence: browserSessionPersistence });
const db = getFirestore(app);


// ---------- estado ----------
let usuario = null;   // usuario de Firebase Auth
let perfil = null;    // documento usuarios/{uid}
let rutaActual = "/";
let ingresosAdmin = []; // última consulta del panel, para el CSV
let cancelarEscucha = null;

const $ = (id) => document.getElementById(id);
const VISTAS = ["cargando", "puerta", "login", "registro", "verificar", "cuenta", "admin", "soporte"];

// ---------- utilidades ----------

// crea elementos sin usar innerHTML (evita inyectar HTML con datos de usuarios)
function el(etiqueta, props = {}, ...hijos) {
  const nodo = document.createElement(etiqueta);
  for (const [clave, valor] of Object.entries(props)) {
    if (clave === "clase") nodo.className = valor;
    else if (clave.startsWith("on")) nodo.addEventListener(clave.slice(2), valor);
    else nodo.setAttribute(clave, valor);
  }
  for (const h of hijos) {
    if (h == null) continue;
    nodo.append(h instanceof Node ? h : document.createTextNode(String(h)));
  }
  return nodo;
}

const formatoFecha = new Intl.DateTimeFormat("es-CR", {
  dateStyle: "medium", timeStyle: "short", timeZone: "America/Costa_Rica"
});

function fechaTexto(ts) {
  if (!ts) return "Registrando…";
  const fecha = ts.toDate ? ts.toDate() : new Date(ts);
  return formatoFecha.format(fecha);
}

function avisar(texto, tipo = "info") {
  const caja = $("aviso");
  caja.textContent = texto;
  caja.className = "aviso" + (tipo === "error" ? " aviso--error" : tipo === "ok" ? " aviso--ok" : "");
  caja.hidden = false;
  caja.setAttribute("role", tipo === "error" ? "alert" : "status");
}

function limpiarAviso() {
  $("aviso").hidden = true;
}

function correoValido(correo) {
  const partes = correo.toLowerCase().split("@");
  return partes.length === 2 && partes[0].length > 0 && DOMINIOS.includes(partes[1]);
}

function mensajeError(e) {
  const codigo = e && e.code ? e.code : "";
  const mensajes = {
    "auth/invalid-credential": "El correo o la contraseña no coinciden.",
    "auth/wrong-password": "El correo o la contraseña no coinciden.",
    "auth/user-not-found": "El correo o la contraseña no coinciden.",
    "auth/invalid-email": "Revisá el formato del correo.",
    "auth/email-already-in-use": "Ya existe una cuenta con ese correo. Iniciá sesión o recuperá tu contraseña.",
    "auth/weak-password": "La contraseña es muy débil. Usá al menos 8 caracteres con letras y números.",
    "auth/too-many-requests": "Hubo demasiados intentos. Esperá unos minutos y probá de nuevo.",
    "auth/network-request-failed": "No hay conexión a internet. Revisá los datos o el WiFi.",
    "permission-denied": "La base de datos rechazó la operación.",
    "unavailable": "No hay conexión con el servidor. Probá de nuevo."
  };
  return mensajes[codigo] || "Algo falló (" + (codigo || "error desconocido") + "). Probá de nuevo.";
}

function bloquear(boton, ocupado, textoOcupado) {
  if (!boton) return;
  if (ocupado) {
    boton.dataset.textoOriginal = boton.textContent;
    boton.textContent = textoOcupado || "Un momento…";
    boton.disabled = true;
  } else {
    boton.textContent = boton.dataset.textoOriginal || boton.textContent;
    boton.disabled = false;
  }
}

// ---------- enlace del lector (código de un solo uso) ----------

// el código se guarda solo en esta pestaña (sessionStorage) y se borra de la barra de direcciones
function guardarPendienteDesdeUrl() {
  const params = new URLSearchParams(location.search);
  const p = (params.get("p") || "").toUpperCase();
  const n = (params.get("n") || "").toUpperCase();
  if (PUERTAS[p] && /^[A-Z0-9]{4,16}$/.test(n)) {
    sessionStorage.setItem("pendiente", JSON.stringify({ puerta: p, codigo: n, hora: Date.now() }));
  }
  history.replaceState(null, "", "/abrir");
}

function leerPendiente() {
  try {
    const pend = JSON.parse(sessionStorage.getItem("pendiente"));
    if (!pend) return null;
    if (Date.now() - pend.hora > VALIDEZ_CODIGO_S * 1000) {
      sessionStorage.removeItem("pendiente");
      return { vencido: true, puerta: pend.puerta };
    }
    return pend;
  } catch {
    return null;
  }
}

// ---------- navegación ----------

function mostrar(nombre) {
  for (const v of VISTAS) $("vista-" + v).hidden = v !== nombre;
  document.querySelectorAll("[data-solo='sesion']").forEach(a => a.hidden = !(usuario && perfil));
  document.querySelectorAll("[data-solo='admin']").forEach(a => a.hidden = !(perfil && perfil.rol === "admin"));
  document.querySelectorAll(".barra__nav a").forEach(a => {
    const activa = (a.getAttribute("href") === "/" && nombre === "cuenta") ||
                   (a.getAttribute("href") === "/" + nombre);
    if (activa) a.setAttribute("aria-current", "page"); else a.removeAttribute("aria-current");
  });
}

function navegar(ruta) {
  limpiarAviso();
  history.pushState(null, "", ruta);
  rutaActual = ruta;
  decidirVista();
  $("principal").focus();
}

document.addEventListener("click", (ev) => {
  const enlace = ev.target.closest("a[data-ruta]");
  if (enlace) {
    ev.preventDefault();
    navegar(enlace.getAttribute("href"));
  }
  const salir = ev.target.closest("[data-accion='salir']");
  if (salir) cerrarSesion();
});

window.addEventListener("popstate", () => {
  rutaActual = location.pathname;
  limpiarAviso();
  decidirVista();
});

// decide qué pantalla mostrar según la sesión y la ruta
async function decidirVista() {
  const ruta = rutaActual;

  if (ruta === "/soporte") return mostrarSoporte();

  if (!usuario) {
    if (ruta === "/registro") return mostrarRegistro(false);
    const pend = leerPendiente();
    $("login-intro").textContent = pend && !pend.vencido
      ? "Para abrir la puerta, iniciá sesión con tu correo del TEC. Si es tu primera vez, creá tu cuenta."
      : "Usá tu correo del TEC y la contraseña que elegiste al registrarte.";
    return mostrar("login");
  }

  if (!perfil) return mostrarRegistro(true);

  if (!usuario.emailVerified) {
    $("verificar-correo").textContent = usuario.email;
    return mostrar("verificar");
  }

  if (ruta === "/abrir") return mostrarPuerta();
  if (ruta === "/admin" && perfil.rol === "admin") return mostrarAdmin();
  return mostrarCuenta();
}

// ---------- sesión ----------

let registrando = false; // mientras se crea la cuenta, el registro controla la pantalla

onAuthStateChanged(auth, async (u) => {
  usuario = u;
  if (registrando) return;
  perfil = null;
  if (u) {
    try {
      const snap = await getDoc(doc(db, "usuarios", u.uid));
      perfil = snap.exists() ? snap.data() : null;
    } catch (e) {
      avisar(mensajeError(e), "error");
    }
  }
  decidirVista();
});

async function cerrarSesion() {
  if (cancelarEscucha) cancelarEscucha();
  await signOut(auth);
  sessionStorage.removeItem("pendiente");
  navegar("/login");
}

// mostrar u ocultar contraseña
document.querySelectorAll(".ver-clave").forEach(btn => {
  btn.addEventListener("click", () => {
    const campo = $(btn.dataset.objetivo);
    const visible = campo.type === "text";
    campo.type = visible ? "password" : "text";
    btn.textContent = visible ? "Mostrar" : "Ocultar";
    btn.setAttribute("aria-pressed", String(!visible));
  });
});

// ---------- inicio de sesión ----------

$("form-login").addEventListener("submit", async (ev) => {
  ev.preventDefault();
  limpiarAviso();
  const correo = $("login-correo").value.trim().toLowerCase();
  const clave = $("login-clave").value;
  const boton = ev.submitter;

  if (!correoValido(correo)) {
    $("login-correo").setAttribute("aria-invalid", "true");
    return avisar("Usá tu correo institucional (@estudiantec.cr o @itcr.ac.cr).", "error");
  }
  $("login-correo").removeAttribute("aria-invalid");

  bloquear(boton, true, "Entrando…");
  // se define a dónde ir antes de entrar, porque onAuthStateChanged
  // es el que muestra la siguiente pantalla
  const rutaAnterior = rutaActual;
  if (rutaActual === "/login" || rutaActual === "/registro") rutaActual = "/";
  if (leerPendiente()) rutaActual = "/abrir";
  try {
    await signInWithEmailAndPassword(auth, correo, clave);
    if (rutaActual !== rutaAnterior) history.replaceState(null, "", rutaActual);
  } catch (e) {
    rutaActual = rutaAnterior;
    avisar(mensajeError(e), "error");
  } finally {
    bloquear(boton, false);
  }
});

$("btn-olvide").addEventListener("click", async () => {
  const correo = $("login-correo").value.trim().toLowerCase();
  if (!correoValido(correo)) {
    $("login-correo").focus();
    return avisar("Escribí tu correo institucional arriba y volvé a tocar “Olvidé mi contraseña”.", "error");
  }
  try {
    await sendPasswordResetEmail(auth, correo);
    avisar("Si el correo está registrado, te llegará un enlace para cambiar la contraseña.", "ok");
  } catch (e) {
    avisar(mensajeError(e), "error");
  }
});

// ---------- registro ----------

// completar = true cuando ya existe la cuenta pero falta el perfil
function mostrarRegistro(completar) {
  $("campo-reg-correo").hidden = completar;
  $("campo-reg-clave").hidden = completar;
  $("campo-reg-clave2").hidden = completar;
  $("registro-volver").hidden = completar;
  $("registro-intro").textContent = completar
    ? "Falta completar tus datos para usar el sistema."
    : "Este registro se hace una sola vez. Después solo vas a necesitar tu correo y contraseña.";
  $("btn-registrar").textContent = completar ? "Guardar mis datos" : "Crear mi cuenta";
  $("form-registro").dataset.completar = completar ? "1" : "";
  mostrar("registro");
}

function validarRegistro(completar) {
  const errores = [];
  const marcar = (id, malo) => malo ? $(id).setAttribute("aria-invalid", "true") : $(id).removeAttribute("aria-invalid");

  const nombre = $("reg-nombre").value.trim().replace(/\s+/g, " ");
  const carrera = $("reg-carrera").value.trim();
  const carne = $("reg-carne").value.trim();
  const correo = $("reg-correo").value.trim().toLowerCase();
  const clave = $("reg-clave").value;
  const clave2 = $("reg-clave2").value;

  const nombreMalo = nombre.length < 5 || nombre.split(" ").length < 2;
  marcar("reg-nombre", nombreMalo);
  if (nombreMalo) errores.push("Escribí tu nombre completo (nombre y apellidos).");

  marcar("reg-carrera", carrera.length < 2);
  if (carrera.length < 2) errores.push("Indicá tu carrera o instancia.");

  const carneMalo = !/^[0-9]{7,12}$/.test(carne);
  marcar("reg-carne", carneMalo);
  if (carneMalo) errores.push("El carné debe tener solo números (7 a 12 dígitos).");

  if (!completar) {
    marcar("reg-correo", !correoValido(correo));
    if (!correoValido(correo)) errores.push("Usá tu correo institucional (@estudiantec.cr o @itcr.ac.cr).");

    const claveMala = clave.length < 8 || !/[A-Za-z]/.test(clave) || !/[0-9]/.test(clave);
    marcar("reg-clave", claveMala);
    if (claveMala) errores.push("La contraseña necesita al menos 8 caracteres, con letras y números.");

    marcar("reg-clave2", clave !== clave2);
    if (clave !== clave2) errores.push("Las contraseñas no coinciden.");
  }

  if (!$("reg-acepto").checked) errores.push("Marcá la casilla de aceptación para continuar.");

  return { errores, datos: { nombre, carrera, carne, correo, clave } };
}

$("form-registro").addEventListener("submit", async (ev) => {
  ev.preventDefault();
  limpiarAviso();
  const completar = $("form-registro").dataset.completar === "1";
  const { errores, datos } = validarRegistro(completar);
  if (errores.length) return avisar(errores.join(" "), "error");

  const boton = $("btn-registrar");
  bloquear(boton, true, "Guardando…");
  registrando = true;
  try {
    let u = usuario;
    if (!completar) {
      const cred = await createUserWithEmailAndPassword(auth, datos.correo, datos.clave);
      u = cred.user;
    }
    await setDoc(doc(db, "usuarios", u.uid), {
      nombre: datos.nombre,
      carrera: datos.carrera,
      carne: datos.carne,
      correo: u.email,
      rol: "usuario",
      activo: false,   // administracion la autoriza despues
      creado: serverTimestamp()
    });
    perfil = (await getDoc(doc(db, "usuarios", u.uid))).data();
    usuario = u;
    if (!u.emailVerified) {
      await sendEmailVerification(u, { url: location.origin + "/" });
    }
    if (rutaActual === "/registro" || rutaActual === "/login") rutaActual = "/";
    if (leerPendiente()) rutaActual = "/abrir";
    $("form-registro").reset();
    registrando = false;
    history.replaceState(null, "", rutaActual);
    decidirVista();
    avisar("Cuenta creada. Confirmá tu correo institucional. Para abrir la puerta, una persona administradora tiene que autorizar tu cuenta.", "ok");
  } catch (e) {
    registrando = false;
    // si la cuenta se creó pero falló el perfil, se pide completar los datos
    if (auth.currentUser && !perfil) {
      usuario = auth.currentUser;
      decidirVista();
    }
    avisar(mensajeError(e), "error");
  } finally {
    bloquear(boton, false);
  }
});

// ---------- verificación de correo ----------

$("btn-ya-verifique").addEventListener("click", async (ev) => {
  const boton = ev.currentTarget;
  bloquear(boton, true, "Revisando…");
  try {
    await usuario.reload();
    await usuario.getIdToken(true); // renueva el token para que las reglas vean email_verified
    usuario = auth.currentUser;
    if (usuario.emailVerified) {
      limpiarAviso();
      if (leerPendiente()) rutaActual = "/abrir";
      decidirVista();
    } else {
      avisar("Todavía no aparece confirmado. Abrí el enlace del correo y volvé a intentar.", "error");
    }
  } catch (e) {
    avisar(mensajeError(e), "error");
  } finally {
    bloquear(boton, false);
  }
});

$("btn-reenviar").addEventListener("click", async () => {
  try {
    await sendEmailVerification(usuario, { url: location.origin + "/" });
    avisar("Correo reenviado a " + usuario.email + ".", "ok");
  } catch (e) {
    avisar(mensajeError(e), "error");
  }
});

// ---------- puerta ----------

function estadoPuerta(clase, texto) {
  $("puerta").className = "puerta puerta--" + clase;
  $("puerta-estado").textContent = texto;
}

function mostrarPuerta() {
  const pend = leerPendiente();
  const boton = $("btn-abrir");
  mostrar("puerta");
  boton.hidden = false;
  boton.disabled = false;
  boton.textContent = "Abrir puerta";

  if (!pend) {
    estadoPuerta("error", "No hay un enlace del lector activo. Acercá el celular al lector junto a la puerta.");
    boton.hidden = true;
    return;
  }
  $("puerta-numero").textContent = pend.puerta;
  $("puerta-titulo").textContent = PUERTAS[pend.puerta] || "Puerta " + pend.puerta;

  if (pend.vencido) {
    estadoPuerta("error", "El enlace venció. Acercá el celular al lector otra vez.");
    boton.hidden = true;
    return;
  }
  // si no esta autorizada igual ve el boton: al tocarlo se registra el
  // intento y se da la alerta (en la pagina y en la puerta)
  estadoPuerta("lista", "Hola, " + perfil.nombre.split(" ")[0] + ". Tocá el botón para abrir la puerta.");
}

// alerta sonora en el celular (3 pitidos). El AudioContext se crea en el
// toque del boton porque Safari no deja sonar audio sin un toque
function sonarAlerta(ctx) {
  try {
    for (let i = 0; i < 3; i++) {
      const osc = ctx.createOscillator();
      const vol = ctx.createGain();
      osc.type = "square";
      osc.frequency.value = 880;
      vol.gain.value = 0.15;
      osc.connect(vol);
      vol.connect(ctx.destination);
      const t = ctx.currentTime + i * 0.35;
      osc.start(t);
      osc.stop(t + 0.22);
    }
  } catch (e) {
    console.error("No se pudo reproducir la alerta:", e);
  }
  if (navigator.vibrate) navigator.vibrate([200, 100, 200, 100, 200]);
}

function mostrarDenegado() {
  estadoPuerta("error", "Acceso denegado. Tu cuenta no está autorizada para entrar al laboratorio F3. El intento quedó registrado y se activó la alerta en la puerta.");
}

$("btn-abrir").addEventListener("click", async () => {
  const pend = leerPendiente();
  const boton = $("btn-abrir");
  if (!pend || pend.vencido) return mostrarPuerta();

  // se crea aqui, durante el toque, para poder sonar despues
  let ctxAudio = null;
  try { ctxAudio = new (window.AudioContext || window.webkitAudioContext)(); } catch (e) {}

  bloquear(boton, true, "Abriendo…");
  estadoPuerta("enviando", "Enviando la orden al lector…");

  // se vuelve a leer el perfil por si administracion lo autorizo o
  // lo suspendio despues de iniciar sesion
  try {
    perfil = (await getDoc(doc(db, "usuarios", usuario.uid))).data();
  } catch (e) {}
  const autorizado = perfil.activo === true;

  // el acceso y la marca de "código usado" se escriben juntos (todo o nada)
  const accesoRef = doc(collection(db, "accesos"));
  const puertaRef = doc(db, "puertas", pend.puerta);
  const lote = writeBatch(db);
  lote.set(accesoRef, {
    uid: usuario.uid,
    nombre: perfil.nombre,
    carne: perfil.carne,
    carrera: perfil.carrera,
    correo: perfil.correo,
    puerta: pend.puerta,
    codigo: pend.codigo,
    estado: autorizado ? "pendiente" : "denegado",
    fecha: serverTimestamp()
  });
  lote.update(puertaRef, {
    usado: true,
    usadoPor: usuario.uid,
    ultimoAcceso: accesoRef.id
  });

  try {
    await lote.commit();
  } catch (e) {
    sessionStorage.removeItem("pendiente");
    bloquear(boton, false);
    boton.hidden = true;
    if (e.code === "permission-denied") {
      estadoPuerta("error", "Este enlace ya se usó o venció. Acercá el celular al lector otra vez.");
    } else {
      estadoPuerta("error", mensajeError(e));
    }
    return;
  }

  sessionStorage.removeItem("pendiente");
  boton.hidden = true;

  // persona no autorizada: alerta visual (puerta roja) y sonora en el celular.
  // El ESP32 ve el acceso "denegado" y da la alerta en la puerta
  if (!autorizado) {
    mostrarDenegado();
    if (ctxAudio) sonarAlerta(ctxAudio);
    return;
  }

  estadoPuerta("enviando", "Ingreso registrado. Esperando que el lector abra la puerta…");

  // se espera la confirmación del ESP32 (cambia estado a "abierto").
  // Se consulta al servidor cada 1 s en lugar de usar onSnapshot, porque en
  // Safari del iPhone la escucha en tiempo real no siempre recibe el cambio
  if (cancelarEscucha) cancelarEscucha();
  const inicio = Date.now();
  let terminado = false;
  const intervalo = setInterval(async () => {
    if (terminado) return;
    if (Date.now() - inicio > 15000) {
      cancelarEscucha();
      estadoPuerta("error", "Tu ingreso quedó registrado, pero el lector no confirmó la apertura. Si la puerta no se abrió, acercá el celular otra vez.");
      return;
    }
    try {
      const snap = await getDocFromServer(accesoRef);
      const datos = snap.data();
      if (terminado || !datos) return;
      if (datos.estado === "abierto") {
        cancelarEscucha();
        estadoPuerta("abierta", "¡Puerta abierta! Tenés 3 segundos para entrar.");
      } else if (datos.estado === "error") {
        cancelarEscucha();
        estadoPuerta("error", "El lector no pudo abrir la puerta. Probá de nuevo o escribí a soporte.");
      }
    } catch (e) {
      console.error("Error consultando el acceso:", e);
    }
  }, 1000);
  cancelarEscucha = () => {
    terminado = true;
    clearInterval(intervalo);
    cancelarEscucha = null;
  };
});

// ---------- mi cuenta ----------

async function mostrarCuenta() {
  $("cuenta-nombre").textContent = perfil.nombre.split(" ")[0];
  $("cuenta-carne").textContent = perfil.carne;
  $("cuenta-carrera").textContent = perfil.carrera;
  $("cuenta-correo").textContent = perfil.correo;
  const estado = $("cuenta-estado");
  estado.replaceChildren(perfil.activo
    ? el("span", { clase: "etiqueta etiqueta--ok" }, "Autorizado")
    : el("span", { clase: "etiqueta etiqueta--error" }, "Sin autorización"));
  mostrar("cuenta");

  const lista = $("lista-mis-ingresos");
  lista.replaceChildren();
  try {
    const q = query(collection(db, "accesos"), where("uid", "==", usuario.uid), orderBy("fecha", "desc"), limit(50));
    const snap = await getDocs(q);
    $("mis-ingresos-vacio").hidden = !snap.empty;
    snap.forEach(d => {
      const a = d.data();
      lista.append(el("li", {},
        el("span", { clase: "historial__fecha" }, fechaTexto(a.fecha)),
        el("span", { clase: "historial__detalle" },
          (PUERTAS[a.puerta] || a.puerta) + (a.estado === "abierto" ? ", puerta abierta" : a.estado === "pendiente" ? ", sin confirmación del lector" : (a.estado === "denegado" || a.estado === "alertado") ? ", acceso denegado" : ", no se abrió"))
      ));
    });
  } catch (e) {
    avisar(mensajeError(e), "error");
  }
}

// ---------- administración ----------

function mostrarAdmin() {
  mostrar("admin");
  if (!$("filtro-desde").value) {
    const hoy = new Date();
    const hace7 = new Date(hoy.getTime() - 7 * 86400000);
    $("filtro-hasta").value = fechaInput(hoy);
    $("filtro-desde").value = fechaInput(hace7);
  }
  cargarIngresos();
}

function fechaInput(fecha) {
  // fecha local en formato AAAA-MM-DD
  const d = new Date(fecha.getTime() - fecha.getTimezoneOffset() * 60000);
  return d.toISOString().slice(0, 10);
}

// pestañas accesibles (flechas izquierda/derecha)
const pestanas = ["ingresos", "usuarios", "soporte"];
function activarPestana(nombre) {
  for (const p of pestanas) {
    const tab = $("tab-" + p);
    const activa = p === nombre;
    tab.setAttribute("aria-selected", String(activa));
    tab.tabIndex = activa ? 0 : -1;
    $("panel-" + p).hidden = !activa;
  }
  $("tab-" + nombre).focus();
  if (nombre === "ingresos") cargarIngresos();
  if (nombre === "usuarios") cargarUsuarios();
  if (nombre === "soporte") cargarTickets();
}
pestanas.forEach((p, i) => {
  $("tab-" + p).addEventListener("click", () => activarPestana(p));
  $("tab-" + p).addEventListener("keydown", (ev) => {
    if (ev.key === "ArrowRight") activarPestana(pestanas[(i + 1) % pestanas.length]);
    if (ev.key === "ArrowLeft") activarPestana(pestanas[(i + pestanas.length - 1) % pestanas.length]);
  });
});

$("form-filtros").addEventListener("submit", (ev) => {
  ev.preventDefault();
  cargarIngresos();
});
$("filtro-texto").addEventListener("input", () => pintarIngresos());

async function cargarIngresos() {
  const desde = new Date($("filtro-desde").value + "T00:00:00");
  const hasta = new Date($("filtro-hasta").value + "T00:00:00");
  hasta.setDate(hasta.getDate() + 1); // incluye todo el día final
  if (isNaN(desde) || isNaN(hasta) || desde >= hasta) {
    return avisar("Revisá el rango de fechas.", "error");
  }
  $("resumen-ingresos").textContent = "Cargando ingresos…";
  try {
    const q = query(collection(db, "accesos"),
      where("fecha", ">=", Timestamp.fromDate(desde)),
      where("fecha", "<", Timestamp.fromDate(hasta)),
      orderBy("fecha", "desc"), limit(1000));
    const snap = await getDocs(q);
    ingresosAdmin = snap.docs.map(d => ({ id: d.id, ...d.data() }));
    pintarIngresos();
  } catch (e) {
    $("resumen-ingresos").textContent = "";
    avisar(mensajeError(e), "error");
  }
}

function filtrarIngresos() {
  const texto = $("filtro-texto").value.trim().toLowerCase();
  if (!texto) return ingresosAdmin;
  return ingresosAdmin.filter(a =>
    [a.nombre, a.carne, a.correo, a.carrera].some(c => (c || "").toLowerCase().includes(texto)));
}

function pintarIngresos() {
  const filas = filtrarIngresos();
  const cuerpo = $("tabla-ingresos");
  cuerpo.replaceChildren();
  const personas = new Set(filas.map(a => a.uid)).size;
  const denegados = filas.filter(a => a.estado === "denegado" || a.estado === "alertado").length;
  $("resumen-ingresos").textContent = filas.length + " registros de " + personas + " personas en el rango elegido (" + denegados + " denegados).";
  for (const a of filas) {
    let etiqueta;
    if (a.estado === "abierto") etiqueta = el("span", { clase: "etiqueta etiqueta--ok" }, "Abierta");
    else if (a.estado === "pendiente") etiqueta = el("span", { clase: "etiqueta" }, "Sin confirmar");
    else if (a.estado === "denegado" || a.estado === "alertado") etiqueta = el("span", { clase: "etiqueta etiqueta--error" }, "Denegado");
    else etiqueta = el("span", { clase: "etiqueta etiqueta--error" }, "Error");
    cuerpo.append(el("tr", {},
      el("td", {}, fechaTexto(a.fecha)),
      el("td", {}, a.nombre),
      el("td", {}, a.carne),
      el("td", {}, a.carrera),
      el("td", {}, a.puerta),
      el("td", {}, etiqueta)));
  }
  if (!filas.length) {
    cuerpo.append(el("tr", {}, el("td", { colspan: "6" }, "No hay ingresos en ese rango.")));
  }
}

// CSV con protección contra fórmulas (Excel ejecuta celdas que empiezan con = + - @)
function celdaCsv(valor) {
  let t = String(valor ?? "");
  if (/^[=+\-@]/.test(t)) t = "'" + t;
  return '"' + t.replace(/"/g, '""') + '"';
}

$("btn-csv").addEventListener("click", () => {
  const filas = filtrarIngresos();
  if (!filas.length) return avisar("No hay ingresos para descargar.", "error");
  const encabezado = ["Fecha y hora", "Nombre", "Carné", "Carrera o instancia", "Correo", "Puerta", "Estado"];
  const lineas = [encabezado.map(celdaCsv).join(",")];
  for (const a of filas) {
    lineas.push([fechaTexto(a.fecha), a.nombre, a.carne, a.carrera, a.correo, a.puerta, a.estado].map(celdaCsv).join(","));
  }
  // BOM para que Excel lea bien las tildes
  const blob = new Blob(["﻿" + lineas.join("\r\n")], { type: "text/csv;charset=utf-8" });
  const enlace = el("a", { href: URL.createObjectURL(blob), download: "ingresos_F3_" + $("filtro-desde").value + "_" + $("filtro-hasta").value + ".csv" });
  document.body.append(enlace);
  enlace.click();
  enlace.remove();
});

async function cargarUsuarios() {
  const cuerpo = $("tabla-usuarios");
  cuerpo.replaceChildren();
  $("resumen-usuarios").textContent = "Cargando usuarios…";
  try {
    const snap = await getDocs(query(collection(db, "usuarios"), orderBy("nombre")));
    const lista = snap.docs.filter(d => d.data().rol !== "dispositivo");
    const sinAut = lista.filter(d => !d.data().activo).length;
    $("resumen-usuarios").textContent = lista.length + " personas registradas, " + sinAut + " sin autorización.";
    for (const d of lista) {
      const u = d.data();
      const boton = el("button", { type: "button", clase: "boton boton--contorno boton--compacto" },
        u.activo ? "Quitar autorización" : "Autorizar");
      boton.addEventListener("click", async () => {
        if (d.id === usuario.uid) return avisar("No podés quitar la autorización de tu propia cuenta.", "error");
        boton.disabled = true;
        try {
          await updateDoc(doc(db, "usuarios", d.id), { activo: !u.activo });
          avisar((u.activo ? "Se quitó la autorización a " : "Se autorizó a ") + u.nombre + ".", "ok");
          cargarUsuarios();
        } catch (e) {
          avisar(mensajeError(e), "error");
          boton.disabled = false;
        }
      });
      cuerpo.append(el("tr", {},
        el("td", {}, u.nombre),
        el("td", {}, u.carne),
        el("td", {}, u.carrera),
        el("td", {}, u.correo),
        el("td", {}, u.rol === "admin" ? "Administración" : "Usuario"),
        el("td", {}, el("span", { clase: u.activo ? "etiqueta etiqueta--ok" : "etiqueta etiqueta--error" }, u.activo ? "Autorizado" : "Sin autorización"), " ", boton)));
    }
  } catch (e) {
    $("resumen-usuarios").textContent = "";
    avisar(mensajeError(e), "error");
  }
}

function tarjetaTicket(id, t, conAccion) {
  const items = [
    el("h3", {}, t.asunto),
    el("p", { clase: "ticket__meta" }, (t.nombre || t.correo) + ", " + fechaTexto(t.fecha)),
    el("p", {}, t.mensaje),
    el("span", { clase: t.estado === "resuelto" ? "etiqueta etiqueta--ok" : "etiqueta" }, t.estado === "resuelto" ? "Resuelto" : "Abierto")
  ];
  if (conAccion && t.estado !== "resuelto") {
    const boton = el("button", { type: "button", clase: "enlace-boton" }, "Marcar como resuelto");
    boton.addEventListener("click", async () => {
      try {
        await updateDoc(doc(db, "soporte", id), { estado: "resuelto" });
        cargarTickets();
      } catch (e) {
        avisar(mensajeError(e), "error");
      }
    });
    items.push(" ", boton);
  }
  return el("li", { clase: "ticket" }, ...items);
}

async function cargarTickets() {
  const lista = $("lista-tickets");
  lista.replaceChildren();
  try {
    const snap = await getDocs(query(collection(db, "soporte"), orderBy("fecha", "desc"), limit(100)));
    $("tickets-vacio").hidden = !snap.empty;
    snap.forEach(d => lista.append(tarjetaTicket(d.id, d.data(), true)));
  } catch (e) {
    avisar(mensajeError(e), "error");
  }
}

// ---------- soporte ----------

async function mostrarSoporte() {
  mostrar("soporte");
  const conSesion = Boolean(usuario && perfil);
  $("form-soporte").hidden = !conSesion;
  $("soporte-sin-sesion").hidden = conSesion;
  $("bloque-mis-tickets").hidden = !conSesion;
  const correo = $("correo-soporte");
  correo.textContent = CORREO_SOPORTE;
  correo.href = "mailto:" + CORREO_SOPORTE;

  if (!conSesion) return;
  const lista = $("lista-mis-tickets");
  lista.replaceChildren();
  try {
    const q = query(collection(db, "soporte"), where("uid", "==", usuario.uid), orderBy("fecha", "desc"), limit(20));
    const snap = await getDocs(q);
    $("bloque-mis-tickets").hidden = snap.empty;
    snap.forEach(d => lista.append(tarjetaTicket(d.id, d.data(), false)));
  } catch (e) {
    avisar(mensajeError(e), "error");
  }
}

$("form-soporte").addEventListener("submit", async (ev) => {
  ev.preventDefault();
  const asunto = $("sop-asunto").value.trim();
  const mensaje = $("sop-mensaje").value.trim();
  if (asunto.length < 3 || mensaje.length < 10) {
    return avisar("Escribí un asunto y una descripción de al menos 10 caracteres.", "error");
  }
  const boton = ev.submitter;
  bloquear(boton, true, "Enviando…");
  try {
    await addDoc(collection(db, "soporte"), {
      uid: usuario.uid,
      nombre: perfil.nombre,
      correo: perfil.correo,
      asunto,
      mensaje,
      estado: "abierto",
      fecha: serverTimestamp()
    });
    $("form-soporte").reset();
    avisar("Solicitud enviada. Te vamos a responder a tu correo institucional.", "ok");
    mostrarSoporte();
  } catch (e) {
    avisar(mensajeError(e), "error");
  } finally {
    bloquear(boton, false);
  }
});

// ---------- arranque ----------

rutaActual = location.pathname;
if (rutaActual.startsWith("/abrir")) {
  guardarPendienteDesdeUrl();
  rutaActual = "/abrir";
}
if (!["/", "/abrir", "/login", "/registro", "/admin", "/soporte"].includes(rutaActual)) {
  rutaActual = "/";
  history.replaceState(null, "", "/");
}
