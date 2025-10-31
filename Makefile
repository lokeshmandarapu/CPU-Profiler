obj-m += perftop.o

all:
	make -C /lib/modules/$(shell uname -r)/build M=$(PWD) modules

clean:
	make -C /lib/modules/$(shell uname -r)/build M=$(PWD) clean

install:
	sudo insmod perftop.ko
	sudo dmesg | tail -n 10

uninstall:
	sudo rmmod perftop
	sudo dmesg | tail -n 10
