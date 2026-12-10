#!/bin/bash

# Script para copiar archivos de USB A a USB B con strip automático
# Preserva hardlinks para ahorrar espacio
# Uso: ./script.sh /ruta/origen /ruta/destino

set -e

# Array asociativo para trackear inodes ya procesados
declare -A inodes_procesados

ORIGEN="${1}"
DESTINO="${2}"

# Colores para output
VERDE='\033[0;32m'
AMARILLO='\033[1;33m'
ROJO='\033[0;31m'
NC='\033[0m' # Sin color

# Función para verificar si un archivo es ejecutable o librería
es_ejecutable_o_lib() {
    local archivo="$1"
    
    # Verificar por extensión
    case "${archivo}" in
        *.so|*.so.*|*.a)
            return 0
            ;;
    esac
    
    # Verificar si es ejecutable ELF
    if file "${archivo}" | grep -q "ELF.*executable\|ELF.*shared object"; then
        return 0
    fi
    
    return 1
}

# Función para copiar y procesar archivo
copiar_archivo() {
    local src="$1"
    local dst="$2"
    
    # Obtener inode y número de hardlinks
    local inode=$(stat -c '%i' "${src}")
    local nlinks=$(stat -c '%h' "${src}")

    if [ -e "$dst" ]; then
       echo -n "."

       return
    fi
    
    # Crear directorio destino si no existe
    mkdir -p "$(dirname "${dst}")"
    
    # Si es un hardlink y ya procesamos el inode original
    if [ "${nlinks}" -gt 1 ] && [ -n "${inodes_procesados[$inode]}" ]; then
        # Crear hardlink en destino
        ln "${inodes_procesados[$inode]}" "${dst}"
        echo -e "  Hardlink: ${dst} -> ${inodes_procesados[$inode]##*/}"
        return
    fi
    
    # Copiar el archivo
    cp -a "${src}" "${dst}"
    
    # Si tiene múltiples hardlinks, registrar este como el original
    if [ "${nlinks}" -gt 1 ]; then
        inodes_procesados[$inode]="${dst}"
    fi
    
    # Si es ejecutable o librería, hacer strip
    if es_ejecutable_o_lib "${src}"; then
        if strip "${dst}" 2>/dev/null; then
            echo -e "${VERDE}✓${NC} Stripped: ${dst}"
        else
            echo -e "${AMARILLO}⚠${NC} No se pudo strip: ${dst}"
        fi
    else
        echo -e "  Copiado: ${dst}"
    fi
}

# Verificar argumentos
if [ $# -ne 2 ]; then
    echo -e "${ROJO}Error:${NC} Uso: $0 /ruta/origen /ruta/destino"
    exit 1
fi

# Verificar que origen existe
if [ ! -d "${ORIGEN}" ]; then
    echo -e "${ROJO}Error:${NC} El directorio origen no existe: ${ORIGEN}"
    exit 1
fi

# Crear directorio destino si no existe
mkdir -p "${DESTINO}"

echo "=========================================="
echo "Copiando de: ${ORIGEN}"
echo "         a: ${DESTINO}"
echo "=========================================="
echo ""

# Recorrer todos los archivos en origen
contador_total=0
contador_stripped=0

# Primero crear estructura de directorios
while IFS= read -r -d '' dir; do
    ruta_relativa="${dir#$ORIGEN}"
    if [ -n "${ruta_relativa}" ]; then
        mkdir -p "${DESTINO}${ruta_relativa}"
    fi
done < <(find "${ORIGEN}" -type d -print0)

# Luego copiar archivos
while IFS= read -r -d '' archivo; do
    # Calcular ruta relativa
    ruta_relativa="${archivo#$ORIGEN}"
    archivo_destino="${DESTINO}${ruta_relativa}"
    
    copiar_archivo "${archivo}" "${archivo_destino}"
    contador_total=$((contador_total + 1))
    
    if es_ejecutable_o_lib "${archivo}"; then
        contador_stripped=$((contador_stripped + 1))
    fi
done < <(find "${ORIGEN}" -type f -print0)

echo ""
echo "Archivos procesados: ${contador_total}"

echo ""
echo "=========================================="
echo -e "${VERDE}Proceso completado${NC}"
echo "Archivos copiados: ${contador_total}"
echo "Archivos stripped: ${contador_stripped}"
echo "Hardlinks preservados: ${#inodes_procesados[@]}"
echo "=========================================="

