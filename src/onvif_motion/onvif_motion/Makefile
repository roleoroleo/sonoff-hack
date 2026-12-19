OBJECTS = onvif_motion.o

all: onvif_motion

onvif_motion.o: onvif_motion.c
	$(CC) -c $< -std=gnu99 -Wall -Os -o $@

onvif_motion: $(OBJECTS)
	$(CC) $(OBJECTS) -Os -o $@
	$(STRIP) $@

.PHONY: clean

clean:
	rm -f onvif_motion
	rm -f $(OBJECTS)

distclean: clean
