# Compiles the C sources of Factory along with the binding.
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
use strict;
use warnings;
use Config;
use ExtUtils::MakeMaker;
use File::Copy qw(copy);

my @files = qw(api cache check clone dates diag fmt host interp json maps net net_win os_posix os_win parallel parse patterns project prove query regex secure testgen util verify);
my $src = '../../src';

# MakeMaker builds in its own folder, so give it small files that include the real ones.
for my $f (@files) {
    open my $out, '>', "c_$f.c" or die "c_$f.c: $!";
    print $out "#define _XOPEN_SOURCE 700\n#include \"$src/$f.c\"\n";
    close $out;
}

WriteMakefile(
    NAME         => 'Factory::Lang',
    VERSION_FROM => 'lib/Factory/Lang.pm',
    ABSTRACT     => 'Use programs written in Factory, a language for code that AI agents write',
    AUTHOR       => 'levyn cabanero',
    LICENSE      => 'mit',
    PREREQ_PM    => { 'JSON::PP' => 0 },
    XS           => { 'Lang.xs' => 'Lang.c' },
    C            => [ 'Lang.c', map { "c_$_.c" } @files ],
    OBJECT       => join(' ', map { "$_\$(OBJ_EXT)" } 'Lang', map { "c_$_" } @files),
    CCFLAGS      => "$Config{ccflags} -std=gnu11",
    OPTIMIZE     => '-O2',
    LIBS         => [ $^O eq 'MSWin32' ? '-lbcrypt -lwinhttp -lpthread' : $^O eq 'darwin' ? '' : '-lm -ldl -lpthread' ],
    clean        => { FILES => 'c_*.c' },
);
