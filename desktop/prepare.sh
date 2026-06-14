# Codeclub: Preparation

. ./conf.sh
. $ldir/script/show.sh

odir="${CLUB_ODIR:-$cdir/desktop/mount}"
oimg=$cdir/desktop/sys.img


function instalar_sistema_lfs() {
    local DIR_ORIGEN="$1"
    local DIR_DESTINO="$2"

    # 1. Validar que se pasen los argumentos correctos
    if [[ -z "$DIR_ORIGEN" || -z "$DIR_DESTINO" ]]; then
        echo "Uso: instalar_sistema_lfs </ruta/a/tarballs> </ruta/al/nuevo/sistema>"
        return 1
    fi

    # 2. Validar que el directorio origen exista
    if [[ ! -d "$DIR_ORIGEN" ]]; then
        echo "Error: El directorio de origen '$DIR_ORIGEN' no existe."
        return 1
    fi

    # 3. Crear el destino si no existe
    if [[ ! -d "$DIR_DESTINO" ]]; then
        echo "El directorio de destino no existe. Creándolo..."
        mkdir -p "$DIR_DESTINO"
    fi

    # 4. Advertencia crítica sobre permisos
    if [[ "$EUID" -ne 0 ]]; then
        echo "⚠️ Advertencia: No estás ejecutando como root."
        echo "Para un sistema LFS, es VITAL ser root para preservar propietarios originales (UID/GID) y permisos especiales."
        read -p "¿Deseas continuar de todos modos? (s/N): " confirmar
        if [[ ! "$confirmar" =~ ^[sS]$ ]]; then
            echo "Operación cancelada."
            return 1
        fi
    fi

    echo "Iniciando desempaquetado en: $DIR_DESTINO"

    # 5. Evitar errores si la carpeta está vacía
    shopt -s nullglob
    local archivos=("$DIR_ORIGEN"/*.tar.*)
    shopt -u nullglob # Restaurar comportamiento por defecto

    if [[ ${#archivos[@]} -eq 0 ]]; then
        echo "Error: No se encontraron archivos comprimidos (.tar.*) en $DIR_ORIGEN."
        return 1
    fi

    # 6. Bucle de extracción
    for paquete in "${archivos[@]}"; do
        echo "Extrayendo: $(basename "$paquete")..."
        
        # -x: Extraer
        # -p: Preservar permisos originales (bits setuid/setgid)
        # --numeric-owner: Usar los números UID/GID del tarball, sin intentar mapearlos a nombres de usuario del host
        # -f: Archivo
        # -C: Cambiar al directorio destino antes de extraer
        if ! tar -xpf "$paquete" --numeric-owner -C "$DIR_DESTINO"; then
            echo "❌ Error crítico al extraer $paquete. Abortando para evitar un sistema corrupto."
            return 1
        fi
    done

    echo "✅ ¡Instalación base completada con éxito en $DIR_DESTINO!"
}

case "$1" in
	disk-create)
		[ -f "$oimg" ] && show_confirm "Ya existe" && sudo rm -rf $oimg
		dd if=/dev/null of=$oimg bs=1M seek=5120 &&\
		sudo mkfs.ext4 -F $oimg
	;;
	
	disk-export)
		umount $2
		dd if="$oimg" of=$2 bs=4M status=progress
	;;
	
	disk-mount)

		say "Montando"
		sudo umount $odir/tmp
		sudo umount $odir
		
		saydir $oimg
		sudo mount -v -t ext4 -o loop $oimg $odir &&\
		
		cd $odir
		
		mkdir -pv tmp
		sudo mount -vt tmpfs tmpfs tmp
		sudo chown $busr tmp
		
	;;
	disk-umount)
		say "Desmontando" "" "$odir"
		sudo umount $odir/tmp
		sudo umount $odir
	;;
	
	join)
		cd "$odir" &&\
		mkdir -pv proc tmp sys run dev root/club/desktop root/club/library
		sudo mount --bind /dev dev/
		sudo mount -vt devpts devpts -o gid=5,mode=0620 "$odir/dev/pts"
		sudo mount -vt proc proc proc
		sudo mount -vt sysfs sysfs sys
		sudo mount -vt tmpfs tmpfs run
		sudo mount -vt tmpfs tmpfs tmp

		sudo mkdir -p tmp/club/{build,src}
		sudo mkdir -p var/club/log

		sudo mount --bind "$cdir/library" root/club/library
		sudo mount --bind "$cdir/desktop" root/club/desktop

		say "join: entrando en nuevo entorno"

		sudo chroot "$odir" /usr/bin/env -i \
			HOME=/root \
			PS1='(desktop prepare chroot) \u:\w\$ ' \
			PATH=/usr/bin:/usr/sbin:/bin \
			makeflags="-j4" \
			testsuiteflags="-j4" \
			bash --login 

		cd "$odir"
		sudo mountpoint -q "$odir/dev/shm" && sudo umount "$odir/dev/shm"
		sudo umount "$odir/dev/pts"
		sudo umount "$odir"/{sys,proc,run,dev}
		sudo umount -r tmp root/club/library root/club/desktop

		say "join: fin"



	;;
	
	disk-load)
		instalar_sistema_lfs $ldir/packages $odir
	;;
	
	*) echo "Use: disk.sh create|export|mount|umount" ;;
esac
