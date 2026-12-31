package Factory::Lang;

# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
use strict;
use warnings;
use JSON::PP ();
use XSLoader;

our $VERSION = '0.4.0';
XSLoader::load('Factory::Lang', $VERSION);

my $json = JSON::PP->new->utf8->canonical->allow_nonref;

sub _wrap {
    my ($class, $handle) = @_;
    my $self = bless { handle => $handle, host => {} }, $class;
    die Factory::Lang::Error->new('program_errors', _diagnostics($handle)) unless _ok($handle);
    return $self;
}

sub _text {
    my ($text) = @_;
    utf8::encode($text) if utf8::is_utf8($text);
    die "the text contains U+0000\n" if $text =~ /\0/;
    return $text;
}

sub load {
    my ($class, $path) = @_;
    return $class->_wrap(_load_file(_text($path)));
}

sub load_text {
    my ($class, $text, %o) = @_;
    return $class->_wrap(_load_text(_text($o{name} // 'program.fact'), _text($text), $json->encode($o{modules} // {})));
}

sub DESTROY {
    my ($self) = @_;
    _unload(delete $self->{handle}) if $self->{handle};
}

# The functions that the program declares as foreign, by name.
sub host {
    my ($self, %functions) = @_;
    $self->{host} = { %{ $self->{host} }, %functions };
    return $self;
}

sub run {
    my ($self, $function, $arguments, $options) = @_;
    my $host = $self->{host};
    my $callback = %$host ? sub {
        my ($name, $text) = @_;
        my $f = $host->{$name} or die "the host has no function `$name`\n";
        my $r = eval { $json->encode($f->($json->decode($text))) };
        if (!defined $r) {
            my $e = $@;
            $e =~ s/\s+\z//;
            die "$e\n" if $e =~ /\S/;
            die "the host failed\n";
        }
        return $r;
    } : undef;
    my $text = _call($self->{handle}, _text($function), $json->encode($arguments // {}), $json->encode($options // {}), $callback);
    my $answer = $json->decode($text);
    my $bad = $answer->{fault} // $answer->{error};
    die Factory::Lang::Error->new($bad->{kind}, $bad->{message}, $answer) if $bad;
    return $answer;
}

sub call { return $_[0]->run(@_[1 .. $#_])->{result} }
sub schema { return $json->decode(_schema($_[0]{handle})) }

package Factory::Lang::Error;

use overload '""' => sub { "$_[0]{kind}: $_[0]{message}" }, fallback => 1;

sub new {
    my ($class, $kind, $message, $answer) = @_;
    return bless { kind => $kind, message => $message, answer => $answer }, $class;
}
sub kind    { $_[0]{kind} }
sub message { $_[0]{message} }
sub answer  { $_[0]{answer} }

1;

__END__

=encoding utf8

=head1 NAME

Factory::Lang - use programs written in Factory from Perl

=head1 SYNOPSIS

    use Factory::Lang;

    my $shop = Factory::Lang->load('shop.fact');
    $shop->host(price => sub { my ($arguments) = @_; return 25 });
    my $total = $shop->call('total', { lines => [{ sku => 'bolt', count => 4 }] });
    # { Ok => 100 }

    my $text = $shop->call('read', { path => 'a.txt' }, { allow_read => '.' });

=head1 DESCRIPTION

Values are what L<JSON::PP> makes of them. Numbers must be numbers and not text,
so add 0 to what was read as text. C<call> returns the result, and C<run> the
whole answer with output and steps. Both die with a C<Factory::Lang::Error>,
which has a C<kind>, a C<message> and the C<answer>. A host function that dies
gives the program an C<Err>. The options are described in F<src/factory.h>.

=head1 LICENSE

MIT. Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com).

=cut
