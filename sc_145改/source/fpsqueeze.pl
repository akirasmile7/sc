#! /usr/bin/perl
use strict;
use warnings;
my $datfile = shift;
my $loopnum = shift || 100;
my $countmap = {};
for (my $i = 0; $i < $loopnum; $i++) {
	open my $sc, "shuf $datfile | ./sc -I- -x0 -l |" or die;
	while (<$sc>) {
#		print;
		if (/#1\s+[01-]{33,} (\w+)/) {
			$countmap->{$1} += 1;
			next;
		}
	}
	close $sc;
}

print "-------------- $datfile\n";
my $top_n = 10;
my $c = 0;
my @codez = sort { $countmap->{$b} <=> $countmap->{$a} } keys %$countmap;
for my $code (@codez) {
	printf "%s %d times\n", $code, $countmap->{$code};
	last if (++$c == $top_n);
}

$c = $codez[0];
system "./sc -E $c";
