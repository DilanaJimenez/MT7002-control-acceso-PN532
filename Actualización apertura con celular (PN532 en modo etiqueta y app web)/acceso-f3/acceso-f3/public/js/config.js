// =========================================================
// Configuración del proyecto
// 1. Pegar aquí los datos de "Configuración del SDK" de Firebase
//    (Consola de Firebase > Configuración del proyecto > Tus apps > Web)
// 2. Estos datos NO son secretos: identifican el proyecto, pero lo que
//    protege la base de datos son las reglas de firestore.rules
// =========================================================

export const firebaseConfig = {
  apiKey: "AIzaSyDnCWkyIpzM588R0tH6Mb7WphrlUIOij8E",
  authDomain: "acceso-f3-tec.firebaseapp.com",
  projectId: "acceso-f3-tec",
  storageBucket: "acceso-f3-tec.firebasestorage.app",
  messagingSenderId: "339593646232",
  appId: "1:339593646232:web:60ffbf106ac62c360580ed",
  measurementId: "G-WZV99TVB4P"
};

// Puertas que existen en el sistema (el id debe coincidir con el
// parámetro p= que emite el PN532 y con el documento puertas/{id})
export const PUERTAS = {
  F3: "Laboratorio F3"
};

// Solo se aceptan correos institucionales del TEC
// (si se cambia aquí, también hay que cambiarlo en firestore.rules)
export const DOMINIOS = ["estudiantec.cr", "itcr.ac.cr"];

// Tiempo de validez del enlace del lector, en segundos
// (debe ser igual al de firestore.rules)
export const VALIDEZ_CODIGO_S = 120;

// Correo de contacto para quien no puede iniciar sesión
export const CORREO_SOPORTE = "dilajimenez@estudiantec.cr";
