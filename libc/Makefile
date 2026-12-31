
###################################################################################
## Module Name:  Makefile                                                        ##
## Project:      AurixOS                                                         ##
##                                                                               ##
## Copyright (c) 2024-2026 Jozef Nagy                                            ##
##                                                                               ##
## This source is subject to the MIT License.                                    ##
## See License.txt in the root of this repository.                               ##
## All other rights reserved.                                                    ##
##                                                                               ##
## THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR    ##
## IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,      ##
## FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE   ##
## AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER        ##
## LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, ##
## OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE ##
## SOFTWARE.                                                                     ##
###################################################################################

.PHONY: all
all:
	@$(ROOT_DIR)/libc/build.sh

.PHONY: install
install:
	@printf "  INSTALL mlibc\n"
	@if [ -d "$(ROOT_DIR)/libc/mlibc-sysroot" ]; then \
		cp -r "$(ROOT_DIR)/libc/mlibc-sysroot/"* "$(SYSROOT_DIR)/"; \
	else \
		printf "  WARNING mlibc sysroot not found, skipping\n" >&2; \
	fi

.PHONY: distclean
distclean:
	@rm -rf mlibc-sysroot