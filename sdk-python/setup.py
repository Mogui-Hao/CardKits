# SPDX-License-Identifier: MIT
"""Setuptools marker: the cardkit package ships a compiled _native extension and .pyi stubs.

This file does not compile C++; build the native module with CMake target cardkit_python_native first.
"""
from setuptools import setup
from setuptools.dist import Distribution


class BinaryDistribution(Distribution):
    def has_ext_modules(self):
        return True


setup(distclass=BinaryDistribution)
