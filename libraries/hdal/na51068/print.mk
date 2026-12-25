# Include one vendor kbuild Makefile in kbuild mode and print its modules:
# what stage.py reads. The vendor Makefiles run find, pwd, awk and echo.
KERNELRELEASE := 4.9.118
include $(VDIR)/Makefile
.PHONY: print-objs
print-objs:
	@echo "OBJM $(obj-m)"
	@$(foreach m,$(obj-m:.o=),echo "OBJS $(m) $($(m)-objs) $($(m)-y)";)
